#include "TcpServer.h"
#include "SocketSession.h"
#include <chrono>
#ifndef _WIN32
#include <fcntl.h>
#include <poll.h>
#endif
#include <cstring> // 包含 memset
#include <limits> // 包含 numeric_limits
#include <algorithm> // 包含 std::min
#ifdef _WIN32
    #include <ws2tcpip.h> // For inet_pton (already included in h), but also define WIN32_LEAN_AND_MEAN etc.
#else // POSIX
#include <arpa/inet.h> // For inet_ntop (示例中注释掉的代码可能用到)
#endif


#include "TcpSend.h"

namespace LSX_LIB::DataTransfer
{
    namespace
    {
        // The listening socket must remain nonblocking even after readiness:
        // a pending connection may disappear before accept(). Restore blocking
        // mode on each client (inheritance differs by platform).
        template<class Socket>
        bool setBlocking(Socket fd, bool blocking)
        {
#ifdef _WIN32
            u_long nonblocking = blocking ? 0 : 1;
            return ::ioctlsocket(fd, FIONBIO, &nonblocking) == 0;
#else
            const int flags = ::fcntl(fd, F_GETFL, 0);
            return flags != -1 &&
                   ::fcntl(fd, F_SETFL, blocking ? (flags & ~O_NONBLOCK) : (flags | O_NONBLOCK)) != -1;
#endif
        }

        template<class Socket>
        bool waitReadable(Socket fd, int timeoutMs)
        {
#ifdef _WIN32
            fd_set readSet;
            FD_ZERO(&readSet);
            FD_SET(fd, &readSet);
            timeval timeout{0, timeoutMs * 1000};
            return ::select(0, &readSet, nullptr, nullptr, &timeout) >= 0 ||
                   WSAGetLastError() == WSAEINTR;
#else
            pollfd ready{fd, POLLIN, 0};
            const int result = ::poll(&ready, 1, timeoutMs);
            return result < 0 ? errno == EINTR : !(ready.revents & (POLLNVAL | POLLERR | POLLHUP));
#endif
        }
    }

    TcpServer::TcpServer(uint16_t port)
    {
#ifdef _WIN32
        // 明确引用初始化符号，避免静态链接器丢弃独立初始化单元。
        (void)detail::ensureWinsock();
#endif
        std::memset(&localAddr, 0, sizeof(localAddr));
        localAddr.sin_family = AF_INET;
        localAddr.sin_port = htons(port);
        localAddr.sin_addr.s_addr = htonl(INADDR_ANY); // 使用 htonl for INADDR_ANY
    }

    uint16_t TcpServer::port() const
    {
        std::lock_guard<std::mutex> lock(mtx);
        sockaddr_in bound{};
#ifdef _WIN32
        if (listenFd == INVALID_SOCKET) return 0;
        int len = sizeof(bound);
#else
        if (listenFd < 0) return 0;
        socklen_t len = sizeof(bound);
#endif
        return ::getsockname(listenFd, reinterpret_cast<sockaddr*>(&bound), &len) == 0
            ? ntohs(bound.sin_port) : 0;
    }

    bool TcpServer::create()
    {
#ifdef _WIN32
        if (!detail::ensureWinsock()) return false;
#endif
        LSX_LIB::LockManager::LockGuard<std::mutex> lock(mtx); // 锁定互斥锁

        if (closing_) return false;
        // 创建监听 socket
#ifdef _WIN32
        if (listenFd != INVALID_SOCKET) return true;
#else
        if (listenFd >= 0) return true;
#endif

#ifdef _WIN32
    listenFd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (listenFd == INVALID_SOCKET) {
        LSX_LIB::LockManager::LockGuard<std::mutex> lock_err(g_error_mutex); // 锁定错误输出
        std::cerr << "[LIBLSX] TcpServer::create: socket failed. Error: " << WSAGetLastError() << std::endl;
        return false;
    }
#else
        listenFd = socket(AF_INET, SOCK_STREAM, 0);
        if (listenFd < 0)
        {
            LSX_LIB::LockManager::LockGuard<std::mutex> lock_err(g_error_mutex); // 锁定错误输出
            std::cerr << "[LIBLSX] TcpServer::create: socket failed. Error: " << strerror(errno) << std::endl;
            return false;
        }
#endif

        // 允许套接字地址重用
        int opt = 1;
        if (setsockopt(listenFd, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&opt), sizeof(opt)) < 0)
        {
#ifdef _WIN32
        LSX_LIB::LockManager::LockGuard<std::mutex> lock_err(g_error_mutex); // 锁定错误输出
        std::cerr << "[LIBLSX] TcpServer::create: setsockopt(SO_REUSEADDR) failed. Error: " << WSAGetLastError() << std::endl;
#else
            LSX_LIB::LockManager::LockGuard<std::mutex> lock_err(g_error_mutex); // 锁定错误输出
            std::cerr << "[LIBLSX] TcpServer::create: setsockopt(SO_REUSEADDR) failed. Error: " << strerror(errno) << std::endl;
#endif
            // 不是关键错误，但报告
        }


        // 绑定 socket
        if (bind(listenFd, reinterpret_cast<struct sockaddr*>(&localAddr),
                 sizeof(localAddr)) < 0)
        {
#ifdef _WIN32
        LSX_LIB::LockManager::LockGuard<std::mutex> lock_err(g_error_mutex); // 锁定错误输出
        std::cerr << "[LIBLSX] TcpServer::create: bind failed. Error: " << WSAGetLastError() << std::endl;
        closesocket(listenFd); // 清理套接字
        listenFd = INVALID_SOCKET;
#else
            LSX_LIB::LockManager::LockGuard<std::mutex> lock_err(g_error_mutex); // 锁定错误输出
            std::cerr << "[LIBLSX] TcpServer::create: bind failed. Error: " << strerror(errno) << std::endl;
            ::close(listenFd); // 清理套接字
            listenFd = -1;
#endif
            return false;
        }

        // 监听连接
        if (listen(listenFd, 5) < 0 || !setBlocking(listenFd, false))
        {
            // 5 是待处理连接队列的大小
#ifdef _WIN32
        LSX_LIB::LockManager::LockGuard<std::mutex> lock_err(g_error_mutex); // 锁定错误输出
        std::cerr << "[LIBLSX] TcpServer::create: listen failed. Error: " << WSAGetLastError() << std::endl;
        closesocket(listenFd); // 清理套接字
        listenFd = INVALID_SOCKET;
#else
            LSX_LIB::LockManager::LockGuard<std::mutex> lock_err(g_error_mutex); // 锁定错误输出
            std::cerr << "[LIBLSX] TcpServer::create: listen failed. Error: " << strerror(errno) << std::endl;
            ::close(listenFd); // 清理套接字
            listenFd = -1;
#endif
            return false;
        }

        // connFd 保持无效状态，直到调用 acceptConnection
        return true;
    }

    bool TcpServer::acceptConnection()
    {
        return acceptConnection(-1);
    }

    bool TcpServer::acceptConnection(int timeout_ms)
    {
        using namespace std::chrono;
        const auto deadline = steady_clock::now() + milliseconds(timeout_ms > 0 ? timeout_ms : 0);
        std::unique_lock<std::mutex> lock(mtx);
        if (accepting_ || closing_) return false;
#ifdef _WIN32
        if (listenFd == INVALID_SOCKET) return false;
#else
        if (listenFd < 0) return false;
#endif
        auto pending = std::make_shared<detail::SocketSession>();
        closePeerLocked();
        for (;;)
        {
            connFd = ::accept(listenFd, nullptr, nullptr);
#ifdef _WIN32
            if (connFd != INVALID_SOCKET) break;
            const auto error = WSAGetLastError();
            if (error != WSAEWOULDBLOCK && error != WSAEINTR) return false;
#else
            if (connFd >= 0) break;
            if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) return false;
#endif
            // No lock across a blocking wait. close() waits for this bounded
            // slice before closing the descriptor, avoiding descriptor reuse.
            int sliceMs = 32;
            if (timeout_ms >= 0)
            {
                const auto remaining = ceil<milliseconds>(deadline - steady_clock::now()).count();
                if (remaining <= 0) return false;
                if (remaining < sliceMs) sliceMs = static_cast<int>(remaining);
            }
            const auto fd = listenFd;
            accepting_ = true;
            lock.unlock();
            const bool ok = waitReadable(fd, sliceMs);
            lock.lock();
            accepting_ = false;
            acceptDone_.notify_all();
            if (closing_ || !ok) return false;
        }
        if (!setBlocking(connFd, true) ||
            !detail::applyTimeouts(connFd, sendTimeoutMs_, receiveTimeoutMs_))
        {
            closePeerLocked();
            return false;
        }
        pending->handle = connFd;
        pending->sendTimeoutMs = sendTimeoutMs_ > 0 ? sendTimeoutMs_ : 0;
        session_ = std::move(pending);
        return true;
    }

    bool TcpServer::send(const uint8_t* data, size_t size)
    {
        const auto started = std::chrono::steady_clock::now();
        std::unique_lock<std::mutex> lock(mtx);
        const auto session = session_;
        const int timeout = sendTimeoutMs_;
        lock.unlock();
        return detail::sendTcp(session, data, size, timeout, started);
    }

    int TcpServer::receive(uint8_t* buffer, size_t size)
    {
        std::unique_lock<std::mutex> lock(mtx);
        const auto session = session_;
        lock.unlock();
        return detail::receiveTcp(session, buffer, size);
    }

    void TcpServer::closePeerLocked()
    {
        detail::detach(session_, connFd, true);
    }

    void TcpServer::closeClientConnectionUnlocked()
    {
        closeClientConnection();
    }

    void TcpServer::closeClientConnection()
    {
        std::lock_guard<std::mutex> lock(mtx);
        closePeerLocked();
    }

    void TcpServer::close()
    {
        std::unique_lock<std::mutex> lock(mtx);
        ++closing_;
        acceptDone_.wait(lock, [this] { return !accepting_; });
        --closing_;
        closePeerLocked(); // 本方法已持有 mtx，直接走不加锁内部实现

#ifdef _WIN32
        if (listenFd != INVALID_SOCKET)
#else
        if (listenFd >= 0)
#endif
        {
#ifdef _WIN32
        closesocket(listenFd);
        listenFd = INVALID_SOCKET; // 设置句柄为无效状态
#else
            ::close(listenFd);
            listenFd = -1; // 设置句柄为无效状态
#endif
            // WSACleanup 由 WinsockManager 处理
            // {
            //     std::lock_guard<std::mutex> lock_out(g_error_mutex); // 锁定输出
            //     std::cout << "TcpServer: Listen socket closed." << std::endl;
            // }
        }
    }


    TcpServer::~TcpServer()
    {
        close(); // 确保在析构时调用 close
    }

    bool TcpServer::setSendTimeout(int timeout_ms)
    {
        std::lock_guard<std::mutex> lock(mtx);
        return detail::configureTcpSend(session_, timeout_ms, sendTimeoutMs_);
    }

    bool TcpServer::setReceiveTimeout(int timeout_ms)
    {
        std::lock_guard<std::mutex> lock(mtx);
        return detail::configureTimeout(connFd, SO_RCVTIMEO, timeout_ms, receiveTimeoutMs_);
    }
} // namespace LSX_LIB
