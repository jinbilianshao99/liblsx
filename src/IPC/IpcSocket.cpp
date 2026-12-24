/**
 * @file IpcSocket.cpp
 * @brief IPC 模块实现（POSIX Unix domain socket）
 */
#ifndef _WIN32
#include "IPC/IpcSocket.h"
#include "ListenerWait.h"

#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstring>

#include <fcntl.h>
#include <poll.h>
#include <chrono>
#include <climits>
#include <sys/stat.h>
#include <sys/time.h>
#include "../DataTransfer/SocketTimeout.h"

namespace LSX_LIB {
namespace IPC {

namespace detail {

// 每次连接独立持有资源。close 先 shutdown，等在途调用释放快照后才 close fd，
// 即使本实例已经重新连接，旧调用也不会操作复用后的描述符。
struct Socket
{
    int fd = -1;
    int wake[2]{-1, -1};
    std::atomic_bool cancelled{false};
    std::timed_mutex reading;
    std::timed_mutex writing;

    Socket() = default;
    Socket(const Socket&) = delete;
    Socket& operator=(const Socket&) = delete;
    ~Socket()
    {
        if (fd >= 0) ::close(fd);
        for (int endpoint : wake)
            if (endpoint >= 0) ::close(endpoint);
    }
};

} // namespace detail

namespace
{
/// 向 fd 应用 SO_RCVTIMEO 超时（timeout_ms <= 0 表示阻塞）；发送超时由 sendAll 内的 MSG_DONTWAIT + poll 控制。
bool applySocketTimeout(int fd, int timeout_ms)
{
    if (fd < 0) return true;
    return DataTransfer::detail::setSocketTimeout(fd, SO_RCVTIMEO, timeout_ms);
}

int openUnixSocket()
{
#ifdef SOCK_CLOEXEC
    return ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
#else
    const int fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd >= 0 && ::fcntl(fd, F_SETFD, FD_CLOEXEC) < 0)
    {
        ::close(fd);
        return -1;
    }
    return fd;
#endif
}

void unlinkOwnedSocket(const std::string& path, dev_t device, ino_t inode)
{
    struct stat current{};
    if (::lstat(path.c_str(), &current) == 0 && S_ISSOCK(current.st_mode) &&
        current.st_dev == device && current.st_ino == inode)
        ::unlink(path.c_str());
}

bool prepareSending(int fd)
{
#if defined(MSG_NOSIGNAL)
    (void)fd;
    return true;
#elif defined(SO_NOSIGPIPE)
    const int enabled = 1;
    return ::setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &enabled, sizeof(enabled)) == 0;
#else
    // Do not change the process-wide SIGPIPE handler.
    (void)fd;
    errno = ENOTSUP;
    return false;
#endif
}

// Include time spent waiting for another writer in the same monotonic budget.
// When bounded, use per-call nonblocking writes so a short write cannot start
// a second full SO_SNDTIMEO interval.
SendResult sendAll(const std::shared_ptr<detail::Socket>& socket, const std::uint8_t* data,
                   std::size_t size, int timeout, std::chrono::steady_clock::time_point start)
{
    using namespace std::chrono;
    if (!socket) return {0, ENOTCONN};
    if (!data && size) return {0, EINVAL};
    const auto deadline = start + milliseconds(timeout > 0 ? timeout : 0);
    std::unique_lock<std::timed_mutex> write(socket->writing, std::defer_lock);
    if (timeout > 0) {
        if (!write.try_lock_until(deadline)) return {0, ETIMEDOUT};
    } else {
        write.lock();
    }
    if (socket->cancelled.load()) return {0, ECANCELED};
    int flags = 0;
#ifdef MSG_NOSIGNAL
    flags |= MSG_NOSIGNAL;
#endif
#ifdef MSG_DONTWAIT
    if (timeout > 0) flags |= MSG_DONTWAIT;
#else
    if (timeout > 0) return {0, ENOTSUP};
#endif
    std::size_t sent = 0;
    while (sent < size) {
        if (timeout > 0 && steady_clock::now() >= deadline) return {sent, ETIMEDOUT};
        const auto n = ::send(socket->fd, data + sent, size - sent, flags);
        if (n > 0) {
            sent += static_cast<std::size_t>(n);
            continue;
        }
        if (n == 0) return {sent, EPIPE};
        const int error = errno;
        if (error == EINTR) continue;
        if (timeout <= 0 || (error != EAGAIN && error != EWOULDBLOCK)) return {sent, error};
        const auto left = ceil<milliseconds>(deadline - steady_clock::now()).count();
        if (left <= 0) return {sent, ETIMEDOUT};
        pollfd waiter{socket->fd, POLLOUT, 0};
        const int status = ::poll(&waiter, 1, static_cast<int>(left));
        if (status == 0) return {sent, ETIMEDOUT};
        if (status < 0 && errno != EINTR) return {sent, errno};
        // Let send() report the actual socket error on hang-up.
    }
    return {sent, 0};
}

ReceiveResult receiveSome(const std::shared_ptr<detail::Socket>& socket,
                          std::uint8_t* buffer, std::size_t size)
{
    if (!socket) return {ReceiveStatus::Error, 0, ENOTCONN};
    if (!buffer || !size) return {ReceiveStatus::Error, 0, EINVAL};
    std::lock_guard<std::timed_mutex> read(socket->reading);
    if (socket->cancelled.load()) return {ReceiveStatus::Error, 0, ECANCELED};
    ssize_t n;
    do {
        n = ::recv(socket->fd, buffer, size > INT_MAX ? INT_MAX : size, 0);
    } while (n < 0 && errno == EINTR);
    if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return {ReceiveStatus::Timeout};
    if (n < 0) return {ReceiveStatus::Error, 0, errno};
    if (!n)
    {
        if (socket->cancelled.load()) return {ReceiveStatus::Error, 0, ECANCELED};
        return {ReceiveStatus::PeerWriteClosed};
    }
    return {ReceiveStatus::Data, static_cast<int>(n)};
}

void disconnect(std::shared_ptr<detail::Socket>& socket)
{
    if (socket)
    {
        socket->cancelled.store(true);
        ::shutdown(socket->fd, SHUT_RDWR);
        socket.reset();
    }
}

bool setBlocking(int fd, bool blocking)
{
    const int flags = ::fcntl(fd, F_GETFL);
    return flags != -1 &&
           ::fcntl(fd, F_SETFL, blocking ? (flags & ~O_NONBLOCK) : (flags | O_NONBLOCK)) == 0;
}

// 不能依赖另一线程 close 监听 fd 或最后一个管道写端来中断等待。
bool prepareListener(detail::Socket& listener)
{
    return setBlocking(listener.fd, false) && detail::openWakePipe(listener.wake);
}

int waitForClient(const detail::Socket& listener, const detail::AcceptDeadline& deadline)
{
    pollfd events[] = {{listener.fd, POLLIN, 0}, {listener.wake[0], POLLIN, 0}};
    for (;;)
    {
        const int remaining = deadline.remainingMs();
        if (!remaining) return -1;
        const int status = ::poll(events, 2, remaining);
        if (status < 0 && errno == EINTR) continue;
        if (status <= 0 || events[1].revents || !(events[0].revents & POLLIN)) return -1;
#ifdef __linux__
        const int fd = ::accept4(listener.fd, nullptr, nullptr, SOCK_CLOEXEC);
#else
        const int fd = ::accept(listener.fd, nullptr, nullptr);
        if (fd >= 0 && (::fcntl(fd, F_SETFD, FD_CLOEXEC) < 0 || !setBlocking(fd, true)))
        {
            ::close(fd);
            return -1;
        }
#endif
        if (fd >= 0) return fd;
        if (errno != EINTR && errno != EAGAIN && errno != EWOULDBLOCK && errno != ECONNABORTED
#ifdef EPROTO
            && errno != EPROTO
#endif
        ) return fd;
    }
}

// Capture a relative server path before bind(), so later chdir() calls
// cannot redirect lstat()/unlink(). Refuse paths that cannot fit sun_path.
bool resolveServerPath(std::string& path)
{
    if (path.empty()) return false;
    if (path.front() == '/') return true;
    char directory[sizeof(sockaddr_un::sun_path)]{};
    if (!::getcwd(directory, sizeof(directory))) return false;
    path = std::string(directory) + (std::strcmp(directory, "/") ? "/" : "") + path;
    return true;
}

bool connectLocal(int fd, const sockaddr_un& address, int timeoutMs)
{
    if (::connect(fd, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) == 0)
        return true;
    // Linux AF_UNIX reports EAGAIN for a full queue; preserve fast failure.
    if (errno != EINPROGRESS || timeoutMs <= 0) return false;
    using namespace std::chrono;
    const auto deadline = steady_clock::now() + milliseconds(timeoutMs);
    for (;;) {
        const auto left = ceil<milliseconds>(deadline - steady_clock::now()).count();
        if (left <= 0) return false;
        pollfd event{fd, POLLOUT, 0};
        const int status = ::poll(&event, 1, static_cast<int>(left));
        if (status < 0 && errno == EINTR) continue;
        if (status <= 0 || !(event.revents & POLLOUT)) return false;
        int error = 0;
        socklen_t size = sizeof(error);
        return ::getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &size) == 0 && !error;
    }
}

bool makeAddress(const std::string& path, sockaddr_un& addr)
{
    if (path.empty() || path.size() >= sizeof(addr.sun_path) ||
        path.find('\0') != std::string::npos) return false;
    addr.sun_family = AF_UNIX;
    std::memcpy(addr.sun_path, path.c_str(), path.size() + 1);
    return true;
}

} // namespace

bool IpcServer::create()
{
    std::lock_guard<std::mutex> lock(mtx_);
    if (listener_) return true;
    sockaddr_un addr{};
    std::string resolved = socket_path_;
    if (!resolveServerPath(resolved) || !makeAddress(resolved, addr)) return false;
    socket_path_ = std::move(resolved);
    auto listener = std::make_shared<detail::Socket>();
    listener->fd = openUnixSocket();
    if (listener->fd < 0 || !prepareListener(*listener)) return false;
    if (::bind(listener->fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0)
        return false;
    struct stat bound{};
    int status;
    do { status = ::lstat(socket_path_.c_str(), &bound); } while (status < 0 && errno == EINTR);
    if (status < 0 || !S_ISSOCK(bound.st_mode)) return false;
    if (::listen(listener->fd, 4) < 0)
    {
        unlinkOwnedSocket(socket_path_, bound.st_dev, bound.st_ino);
        return false;
    }
    socket_device_ = bound.st_dev;
    socket_inode_ = bound.st_ino;
    listener_ = std::move(listener);
    return true;
}

bool IpcServer::acceptClient()
{
    const auto start = std::chrono::steady_clock::now();
    std::unique_lock<std::mutex> lock(mtx_);
    auto listener = listener_;
    if (!listener || connection_) return false;
    const detail::AcceptDeadline deadline(start, timeout_ms_);
    lock.unlock();
    std::unique_lock<std::timed_mutex> read(listener->reading, std::defer_lock);
    if (!deadline.acquire(read)) return false;
    lock.lock();
    if (listener != listener_ || connection_) return false;
    lock.unlock();

    auto client = std::make_shared<detail::Socket>();
    client->fd = waitForClient(*listener, deadline);
    if (client->fd < 0) return false;
    lock.lock();
    if (listener != listener_ || !prepareSending(client->fd) ||
        !applySocketTimeout(client->fd, timeout_ms_)) return false;
    connection_ = std::move(client);
    return true;
}

bool IpcServer::send(const std::uint8_t* data, std::size_t size)
{
    return sendWithProgress(data, size).complete();
}

SendResult IpcServer::sendWithProgress(const std::uint8_t* data, std::size_t size)
{
    const auto start = std::chrono::steady_clock::now();
    std::unique_lock<std::mutex> lock(mtx_);
    auto snapshot = connection_;
    const int timeout = timeout_ms_;
    lock.unlock();
    return sendAll(snapshot, data, size, timeout, start);
}

int IpcServer::receive(std::uint8_t* buffer, std::size_t size)
{
    const auto result = receiveWithStatus(buffer, size);
    return result.status == ReceiveStatus::Error ? -1 : result.bytes;
}

ReceiveResult IpcServer::receiveWithStatus(std::uint8_t* buffer, std::size_t size)
{
    std::unique_lock<std::mutex> lock(mtx_);
    auto snapshot = connection_;
    lock.unlock();
    return receiveSome(snapshot, buffer, size);
}

void IpcServer::closeClient()
{
    std::lock_guard<std::mutex> lock(mtx_);
    closeClientUnlocked();
}

void IpcServer::closeClientUnlocked()
{
    disconnect(connection_);
}

void IpcServer::close()
{
    std::lock_guard<std::mutex> lock(mtx_);
    closeClientUnlocked();
    if (listener_)
    {
        detail::interruptListener(listener_->wake[1]);
        listener_.reset();
        unlinkOwnedSocket(socket_path_, socket_device_, socket_inode_);
    }
}

bool IpcServer::setReceiveTimeout(int timeout_ms)
{
    std::lock_guard<std::mutex> lock(mtx_);
    if (connection_ && !applySocketTimeout(connection_->fd, timeout_ms)) return false;
    timeout_ms_ = timeout_ms;
    return true;
}

bool IpcClient::create()
{
    std::lock_guard<std::mutex> lock(mtx_);
    if (connection_) return true;
    sockaddr_un addr{};
    if (!makeAddress(socket_path_, addr)) return false;
    auto client = std::make_shared<detail::Socket>();
    client->fd = openUnixSocket();
    // 本地连接在监听队列已满时及时返回失败，而非持有状态锁无限等待。
    if (client->fd < 0 || !setBlocking(client->fd, false) ||
        !connectLocal(client->fd, addr, timeout_ms_) || !prepareSending(client->fd) ||
        !setBlocking(client->fd, true) || !applySocketTimeout(client->fd, timeout_ms_))
        return false;
    connection_ = std::move(client);
    return true;
}

bool IpcClient::send(const std::uint8_t* data, std::size_t size)
{
    return sendWithProgress(data, size).complete();
}

SendResult IpcClient::sendWithProgress(const std::uint8_t* data, std::size_t size)
{
    const auto start = std::chrono::steady_clock::now();
    std::unique_lock<std::mutex> lock(mtx_);
    auto snapshot = connection_;
    const int timeout = timeout_ms_;
    lock.unlock();
    return sendAll(snapshot, data, size, timeout, start);
}

int IpcClient::receive(std::uint8_t* buffer, std::size_t size)
{
    const auto result = receiveWithStatus(buffer, size);
    return result.status == ReceiveStatus::Error ? -1 : result.bytes;
}

ReceiveResult IpcClient::receiveWithStatus(std::uint8_t* buffer, std::size_t size)
{
    std::unique_lock<std::mutex> lock(mtx_);
    auto snapshot = connection_;
    lock.unlock();
    return receiveSome(snapshot, buffer, size);
}

bool IpcClient::setReceiveTimeout(int timeout_ms)
{
    std::lock_guard<std::mutex> lock(mtx_);
    if (connection_ && !applySocketTimeout(connection_->fd, timeout_ms)) return false;
    timeout_ms_ = timeout_ms;
    return true;
}

void IpcClient::close()
{
    std::lock_guard<std::mutex> lock(mtx_);
    disconnect(connection_);
}

} // namespace IPC
} // namespace LSX_LIB

#endif // !_WIN32
