#include "TcpClient.h"
#include "EndpointText.h"
#include "SocketSession.h"
#include "TcpSend.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <climits>
#include <cstring>
#include <limits>
#ifndef _WIN32
#include <poll.h>
#endif

namespace LSX_LIB::DataTransfer
{
    TcpClient::TcpClient(const std::string& ip, uint16_t port)
    {
#ifdef _WIN32
        (void)detail::ensureWinsock();
#endif
        std::memset(&serverAddr, 0, sizeof(serverAddr));
        serverAddr.sin_family = AF_INET;
        serverAddr.sin_port = htons(port);
        addrValid_ = detail::validEndpointText(ip) &&
                     inet_pton(AF_INET, ip.c_str(), &serverAddr.sin_addr) == 1;
    }

    bool TcpClient::create()
    {
        return connect(0);
    }

    bool TcpClient::connect(int timeout_ms)
    {
#ifdef _WIN32
        if (!detail::ensureWinsock()) return false;
#endif
        sockaddr_in addr{};
        int sendMs = -1;
        int recvMs = -1;
        {
            std::lock_guard<std::mutex> lock(mtx);
            if (!addrValid_) return false;
            if (sockfd != detail::invalidHandle) return true;
            if (connecting_) return false;
            connecting_ = true;
            connectCancelled_.store(false);
            addr = serverAddr;
            sendMs = sendTimeoutMs_;
            recvMs = receiveTimeoutMs_;
        }

        auto finishGuard = [&]() {
            std::lock_guard<std::mutex> lock(mtx);
            connecting_ = false;
        };

        auto pending = std::make_shared<detail::SocketSession>();
        if (!pending->wake.valid()) { finishGuard(); return false; }
#ifdef _WIN32
        detail::SocketHandle fd = detail::createSocket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
#else
        detail::SocketHandle fd = detail::createSocket(AF_INET, SOCK_STREAM, 0);
#endif
        if (fd == detail::invalidHandle)
        {
            finishGuard();
            std::lock_guard<std::mutex> lock_err(g_error_mutex);
            std::cerr << "[LIBLSX] TcpClient::connect: socket failed. Error: "
#ifdef _WIN32
                      << WSAGetLastError()
#else
                      << strerror(errno)
#endif
                      << std::endl;
            return false;
        }

        auto closeTemp = [&fd]() {
            if (fd != detail::invalidHandle) {
#ifdef _WIN32
                ::closesocket(fd);
#else
                ::close(fd);
#endif
                fd = detail::invalidHandle;
            }
        };

#if defined(SO_NOSIGPIPE) && !defined(MSG_NOSIGNAL)
        {
            const int noSigpipe = 1;
            ::setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &noSigpipe, sizeof(noSigpipe));
        }
#endif

        // 统一在非阻塞模式下完成 connect + wait（避免持有 mtx 跨网络等待）。
        if (!detail::setSocketNonblocking(fd, true))
        {
            closeTemp();
            finishGuard();
            return false;
        }

        bool connected = false;
        const int rc = ::connect(fd, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr));
        if (rc == 0)
        {
            connected = true;
        }
        else
        {
#ifdef _WIN32
            const int err = WSAGetLastError();
            const bool inProgress = (err == WSAEWOULDBLOCK || err == WSAEINPROGRESS || err == WSAEALREADY);
#else
            const int err = errno;
            const bool inProgress = (err == EINPROGRESS || err == EALREADY || err == EINTR);
#endif
            if (inProgress)
            {
                using namespace std::chrono;
                const bool hasTimeout = timeout_ms > 0;
                const auto deadline = hasTimeout
                    ? steady_clock::now() + milliseconds(timeout_ms)
                    : (steady_clock::time_point::max)();
                while (!connectCancelled_.load())
                {
                    int sliceMs = 50;
                    if (hasTimeout)
                    {
                        const auto left = ceil<milliseconds>(deadline - steady_clock::now()).count();
                        if (left <= 0) break;
                        if (left < sliceMs) sliceMs = static_cast<int>(left);
                    }
#ifdef _WIN32
                    fd_set writeSet, errSet;
                    FD_ZERO(&writeSet);
                    FD_ZERO(&errSet);
                    FD_SET(fd, &writeSet);
                    FD_SET(fd, &errSet);
                    timeval tv{sliceMs / 1000, (sliceMs % 1000) * 1000};
                    const int ready = ::select(0, nullptr, &writeSet, &errSet, &tv);
                    if (ready == 0) continue;
                    if (ready < 0) {
                        if (WSAGetLastError() == WSAEINTR) continue;
                        break;
                    }
#else
                    pollfd pfd{fd, POLLOUT, 0};
                    const int ready = ::poll(&pfd, 1, sliceMs);
                    if (ready == 0) continue;
                    if (ready < 0) {
                        if (errno == EINTR) continue;
                        break;
                    }
#endif
                    int soError = 0;
#ifdef _WIN32
                    int soLen = sizeof(soError);
#else
                    socklen_t soLen = sizeof(soError);
#endif
                    if (::getsockopt(fd, SOL_SOCKET, SO_ERROR,
                                     reinterpret_cast<char*>(&soError), &soLen) == 0 && soError == 0)
                    {
                        connected = true;
                    }
                    break;
                }
            }
        }

        if (!connected || connectCancelled_.load())
        {
            closeTemp();
            finishGuard();
            return false;
        }

#ifndef _WIN32
        // POSIX 恢复阻塞模式，与 TcpServer::acceptConnection 保持对称（I/O 使用 poll + MSG_DONTWAIT）。
        if (!detail::setSocketNonblocking(fd, false) ||
            !detail::applyTimeouts(fd, sendMs, recvMs))
        {
            closeTemp();
            finishGuard();
            return false;
        }
#else
        (void)sendMs;
        (void)recvMs;
#endif

        std::lock_guard<std::mutex> lock(mtx);
        connecting_ = false;
        if (connectCancelled_.load() || sockfd != detail::invalidHandle)
        {
            closeTemp();
            return false;
        }
        sockfd = fd;
        pending->handle = sockfd;
        pending->sendTimeoutMs = sendTimeoutMs_ > 0 ? sendTimeoutMs_ : 0;
        session_ = std::move(pending);
        return true;
    }

    bool TcpClient::send(const uint8_t* data, size_t size)
    {
        const auto started = std::chrono::steady_clock::now();
        std::unique_lock<std::mutex> lock(mtx);
        const auto session = session_;
        const int timeout = sendTimeoutMs_;
        lock.unlock();
        return detail::sendTcp(session, data, size, timeout, started);
    }

    TcpReceive TcpClient::receiveWithStatus(uint8_t* buffer, size_t size)
    {
        std::unique_lock<std::mutex> lock(mtx);
        const auto session = session_;
        const int timeout = receiveTimeoutMs_;
        lock.unlock();
        return detail::receiveTcpWithStatus(session, buffer, size, timeout);
    }

    int TcpClient::receive(uint8_t* buffer, size_t size)
    {
        return receiveWithStatus(buffer, size).legacyCount();
    }

    void TcpClient::close()
    {
        connectCancelled_.store(true);
        std::lock_guard<std::mutex> lock(mtx);
        detail::detach(session_, sockfd, true);
    }

    TcpClient::~TcpClient()
    {
        close();
    }

    bool TcpClient::setSendTimeout(int timeout_ms)
    {
        std::lock_guard<std::mutex> lock(mtx);
        return detail::configureTcpSend(session_, timeout_ms, sendTimeoutMs_);
    }

    bool TcpClient::setReceiveTimeout(int timeout_ms)
    {
        std::lock_guard<std::mutex> lock(mtx);
        if (timeout_ms < -1) return false;
#ifdef _WIN32
        receiveTimeoutMs_ = timeout_ms > 0 ? timeout_ms : 0;
        return true;
#else
        return detail::configureTimeout(sockfd, SO_RCVTIMEO, timeout_ms, receiveTimeoutMs_);
#endif
    }
} // namespace LSX_LIB::DataTransfer
