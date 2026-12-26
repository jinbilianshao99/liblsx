#include "TcpServer.h"
#include "SocketSession.h"
#include "TcpSend.h"
#include "WakeSignal.h"
#include <algorithm>
#include <chrono>
#include <climits>
#include <cstring>
#include <limits>
#ifndef _WIN32
#include <arpa/inet.h>
#include <fcntl.h>
#include <poll.h>
#endif

namespace LSX_LIB::DataTransfer
{
    namespace
    {
        bool waitAcceptReady(detail::SocketHandle fd,
                             const std::shared_ptr<detail::WakeSignal>& wake,
#ifdef _WIN32
                             WSAEVENT acceptEvent,
#endif
                             int timeoutMs)
        {
#ifdef _WIN32
            if (!wake || !wake->valid() || acceptEvent == WSA_INVALID_EVENT) return false;
            WSAEVENT events[2]{acceptEvent, wake->handle()};
            const DWORD waitMs = timeoutMs < 0 ? WSA_INFINITE : static_cast<DWORD>(timeoutMs);
            const DWORD res = ::WSAWaitForMultipleEvents(2, events, FALSE, waitMs, FALSE);
            if (res == WSA_WAIT_EVENT_0)
            {
                WSANETWORKEVENTS ne{};
                (void)::WSAEnumNetworkEvents(fd, acceptEvent, &ne);
                return (ne.lNetworkEvents & FD_ACCEPT) != 0;
            }
            return false;
#else
            pollfd pfds[2]{
                {fd, POLLIN, 0},
                {wake ? wake->fd() : -1, POLLIN, 0}
            };
            const nfds_t nfds = (wake && wake->valid()) ? 2 : 1;
            const int result = ::poll(pfds, nfds, timeoutMs);
            if (result <= 0) return false;
            if (nfds == 2 && (pfds[1].revents & POLLIN)) return false;
            return !(pfds[0].revents & (POLLNVAL | POLLERR | POLLHUP));
#endif
        }

        detail::SocketHandle acceptSocket(detail::SocketHandle listenFd) noexcept
        {
#ifdef _WIN32
            return ::accept(listenFd, nullptr, nullptr);
#elif defined(__linux__) && defined(SOCK_CLOEXEC)
            const int fd = ::accept4(listenFd, nullptr, nullptr, SOCK_CLOEXEC);
            if (fd >= 0 || errno != EINVAL) return fd;
            const int fd2 = ::accept(listenFd, nullptr, nullptr);
            if (fd2 >= 0) (void)::fcntl(fd2, F_SETFD, FD_CLOEXEC);
            return fd2;
#else
            const int fd = ::accept(listenFd, nullptr, nullptr);
            if (fd >= 0) (void)::fcntl(fd, F_SETFD, FD_CLOEXEC);
            return fd;
#endif
        }
    } // namespace

    TcpServer::TcpServer(uint16_t port)
        : acceptWake_(std::make_shared<detail::WakeSignal>())
    {
#ifdef _WIN32
        (void)detail::ensureWinsock();
#endif
        std::memset(&localAddr, 0, sizeof(localAddr));
        localAddr.sin_family = AF_INET;
        localAddr.sin_port = htons(port);
        localAddr.sin_addr.s_addr = htonl(INADDR_ANY);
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
        LSX_LIB::LockManager::LockGuard<std::mutex> lock(mtx);

        if (closing_) return false;
        if (listenFd != detail::invalidHandle) return true;

        if (!acceptWake_ || !acceptWake_->valid())
            acceptWake_ = std::make_shared<detail::WakeSignal>();
        if (!acceptWake_->valid()) return false;
        acceptWake_->reset();

#ifdef _WIN32
        listenFd = detail::createSocket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
#else
        listenFd = detail::createSocket(AF_INET, SOCK_STREAM, 0);
#endif
        if (listenFd == detail::invalidHandle)
        {
            LSX_LIB::LockManager::LockGuard<std::mutex> lock_err(g_error_mutex);
            std::cerr << "[LIBLSX] TcpServer::create: socket failed. Error: "
#ifdef _WIN32
                      << WSAGetLastError()
#else
                      << strerror(errno)
#endif
                      << std::endl;
            return false;
        }

#ifdef _WIN32
        {
            int exclusive = 1;
            ::setsockopt(listenFd, SOL_SOCKET, SO_EXCLUSIVEADDRUSE,
                         reinterpret_cast<const char*>(&exclusive), sizeof(exclusive));
        }
#else
        int opt = 1;
        if (setsockopt(listenFd, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&opt), sizeof(opt)) < 0)
        {
            LSX_LIB::LockManager::LockGuard<std::mutex> lock_err(g_error_mutex);
            std::cerr << "[LIBLSX] TcpServer::create: setsockopt(SO_REUSEADDR) failed. Error: " << strerror(errno) << std::endl;
        }
#endif

        if (bind(listenFd, reinterpret_cast<struct sockaddr*>(&localAddr), sizeof(localAddr)) < 0)
        {
            LSX_LIB::LockManager::LockGuard<std::mutex> lock_err(g_error_mutex);
            std::cerr << "[LIBLSX] TcpServer::create: bind failed. Error: "
#ifdef _WIN32
                      << WSAGetLastError() << std::endl;
            closesocket(listenFd);
            listenFd = INVALID_SOCKET;
#else
                      << strerror(errno) << std::endl;
            ::close(listenFd);
            listenFd = -1;
#endif
            return false;
        }

        if (listen(listenFd, 5) < 0 || !detail::setSocketNonblocking(listenFd, true))
        {
            LSX_LIB::LockManager::LockGuard<std::mutex> lock_err(g_error_mutex);
            std::cerr << "[LIBLSX] TcpServer::create: listen failed. Error: "
#ifdef _WIN32
                      << WSAGetLastError() << std::endl;
            closesocket(listenFd);
            listenFd = INVALID_SOCKET;
#else
                      << strerror(errno) << std::endl;
            ::close(listenFd);
            listenFd = -1;
#endif
            return false;
        }

        return true;
    }

    bool TcpServer::acceptConnection()
    {
        return acceptConnection(-1);
    }

    bool TcpServer::acceptConnection(int timeout_ms)
    {
        using namespace std::chrono;
        const bool hasTimeout = timeout_ms >= 0;
        const auto deadline = timeout_ms > 0
            ? steady_clock::now() + milliseconds(timeout_ms)
            : steady_clock::now();
        std::unique_lock<std::mutex> lock(mtx);
        if (accepting_ || closing_) return false;
        if (listenFd == detail::invalidHandle) return false;
        auto wake = acceptWake_;
#ifdef _WIN32
        struct EventGuard {
            WSAEVENT ev = ::WSACreateEvent();
            ~EventGuard() { if (ev != WSA_INVALID_EVENT) ::WSACloseEvent(ev); }
        } acceptEvent;
        if (acceptEvent.ev == WSA_INVALID_EVENT ||
            ::WSAEventSelect(listenFd, acceptEvent.ev, FD_ACCEPT) != 0)
        {
            return false;
        }
#endif
        auto pending = std::make_shared<detail::SocketSession>();
        if (!pending->wake.valid()) return false;
        closePeerLocked();
        for (;;)
        {
            connFd = acceptSocket(listenFd);
#ifdef _WIN32
            if (connFd != INVALID_SOCKET) break;
            const auto error = WSAGetLastError();
            if (error == WSAECONNRESET) continue;
            if (error != WSAEWOULDBLOCK && error != WSAEINTR) return false;
#else
            if (connFd >= 0) break;
            if (errno == ECONNABORTED
#ifdef EPROTO
                || errno == EPROTO
#endif
            ) continue;
            if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) return false;
#endif
            int waitMs = -1;
            if (hasTimeout)
            {
                const auto remaining = ceil<milliseconds>(deadline - steady_clock::now()).count();
                if (remaining <= 0) return false;
                waitMs = static_cast<int>(remaining > INT_MAX ? INT_MAX : remaining);
            }
            const auto fd = listenFd;
            accepting_ = true;
            lock.unlock();
            const bool ok = waitAcceptReady(fd, wake,
#ifdef _WIN32
                                            acceptEvent.ev,
#endif
                                            waitMs);
            lock.lock();
            accepting_ = false;
            acceptDone_.notify_all();
            if (closing_ || !ok) return false;
        }
#if defined(SO_NOSIGPIPE) && !defined(MSG_NOSIGNAL)
        {
            const int noSigpipe = 1;
            ::setsockopt(connFd, SOL_SOCKET, SO_NOSIGPIPE, &noSigpipe, sizeof(noSigpipe));
        }
#endif
#ifdef _WIN32
        if (!detail::setSocketNonblocking(connFd, true))
        {
            closePeerLocked();
            return false;
        }
#else
        if (!detail::setSocketNonblocking(connFd, false) ||
            !detail::applyTimeouts(connFd, sendTimeoutMs_, receiveTimeoutMs_))
        {
            closePeerLocked();
            return false;
        }
#endif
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

    TcpReceive TcpServer::receiveWithStatus(uint8_t* buffer, size_t size)
    {
        std::unique_lock<std::mutex> lock(mtx);
        const auto session = session_;
        const int timeout = receiveTimeoutMs_;
        lock.unlock();
        return detail::receiveTcpWithStatus(session, buffer, size, timeout);
    }

    int TcpServer::receive(uint8_t* buffer, size_t size)
    {
        return receiveWithStatus(buffer, size).legacyCount();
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
        if (acceptWake_) acceptWake_->signal();
        acceptDone_.wait(lock, [this] { return !accepting_; });
        --closing_;
        closePeerLocked();

        if (listenFd != detail::invalidHandle)
        {
#ifdef _WIN32
            closesocket(listenFd);
            listenFd = INVALID_SOCKET;
#else
            ::close(listenFd);
            listenFd = -1;
#endif
        }
    }

    TcpServer::~TcpServer()
    {
        close();
    }

    bool TcpServer::setSendTimeout(int timeout_ms)
    {
        std::lock_guard<std::mutex> lock(mtx);
        return detail::configureTcpSend(session_, timeout_ms, sendTimeoutMs_);
    }

    bool TcpServer::setReceiveTimeout(int timeout_ms)
    {
        std::lock_guard<std::mutex> lock(mtx);
        if (timeout_ms < -1) return false;
#ifdef _WIN32
        receiveTimeoutMs_ = timeout_ms > 0 ? timeout_ms : 0;
        return true;
#else
        return detail::configureTimeout(connFd, SO_RCVTIMEO, timeout_ms, receiveTimeoutMs_);
#endif
    }
} // namespace LSX_LIB::DataTransfer
