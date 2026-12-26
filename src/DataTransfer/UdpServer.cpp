#include "UdpServer.h"
#include "UdpRead.h"
#include <cstring>
#include <limits>

#include "SocketTimeout.h"

namespace LSX_LIB::DataTransfer
{
    UdpServer::UdpServer(uint16_t port)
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

    uint16_t UdpServer::port() const
    {
        std::lock_guard<std::mutex> lock(mtx);
        sockaddr_in bound{};
#ifdef _WIN32
        if (sockfd == INVALID_SOCKET) return 0;
        int len = sizeof(bound);
#else
        if (sockfd < 0) return 0;
        socklen_t len = sizeof(bound);
#endif
        return ::getsockname(sockfd, reinterpret_cast<sockaddr*>(&bound), &len) == 0
            ? ntohs(bound.sin_port) : 0;
    }

    bool UdpServer::create()
    {
#ifdef _WIN32
        if (!detail::ensureWinsock()) return false;
#endif
        LSX_LIB::LockManager::LockGuard<std::mutex> lock(mtx); // 锁定互斥锁

#ifdef _WIN32
        if (sockfd != INVALID_SOCKET) return true;
#else
        if (sockfd >= 0) return true;
#endif
        auto pending = std::make_shared<detail::SocketSession>();
        if (!pending->wake.valid()) return false;

#ifdef _WIN32
        sockfd = detail::createSocket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (sockfd == INVALID_SOCKET) {
            LSX_LIB::LockManager::LockGuard<std::mutex> lock_err(g_error_mutex);
            std::cerr << "[LIBLSX] UdpServer::create: socket failed. Error: " << WSAGetLastError() << std::endl;
            return false;
        }
        detail::disableUdpConnReset(sockfd);
        if (!detail::setSocketNonblocking(sockfd, true)) {
            ::closesocket(sockfd);
            sockfd = INVALID_SOCKET;
            return false;
        }
#else
        sockfd = detail::createSocket(AF_INET, SOCK_DGRAM, 0);
        if (sockfd < 0)
        {
            LSX_LIB::LockManager::LockGuard<std::mutex> lock_err(g_error_mutex);
            std::cerr << "[LIBLSX] UdpServer::create: socket failed. Error: " << strerror(errno) << std::endl;
            return false;
        }
#endif
#ifdef _WIN32
        {
            int exclusive = 1;
            ::setsockopt(sockfd, SOL_SOCKET, SO_EXCLUSIVEADDRUSE,
                         reinterpret_cast<const char*>(&exclusive), sizeof(exclusive));
        }
#else
        // 允许套接字地址重用
        int opt = 1;
        if (setsockopt(sockfd, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&opt), sizeof(opt)) < 0)
        {
            LSX_LIB::LockManager::LockGuard<std::mutex> lock_err(g_error_mutex); // 锁定错误输出
            std::cerr << "[LIBLSX] UdpServer::create: setsockopt(SO_REUSEADDR) failed. Error: " << strerror(errno) << std::endl;
            // 不是关键错误，但报告
        }
#endif

        if (bind(sockfd,
                 reinterpret_cast<struct sockaddr*>(&localAddr),
                 sizeof(localAddr)) < 0 ||
            !detail::applyTimeouts(sockfd, sendTimeoutMs_, receiveTimeoutMs_))
        {
#ifdef _WIN32
    LSX_LIB::LockManager::LockGuard<std::mutex> lock_err(g_error_mutex); // 锁定错误输出
    std::cerr << "[LIBLSX] UdpServer::create: bind or timeout configuration failed. Error: " << WSAGetLastError() << std::endl;
    closesocket(sockfd); // 清理套接字
    sockfd = INVALID_SOCKET;
#else
            LSX_LIB::LockManager::LockGuard<std::mutex> lock_err(g_error_mutex); // 锁定错误输出
            std::cerr << "[LIBLSX] UdpServer::create: bind or timeout configuration failed. Error: " << strerror(errno) << std::endl;
            ::close(sockfd); // 清理套接字
            sockfd = -1;
#endif
            return false;
        }
        pending->handle = sockfd;
        session_ = std::move(pending);
        return true;
    }

    bool UdpServer::send(const uint8_t* data, size_t size)
    {
        (void)data; (void)size; // UDP 服务器无目标地址，send 不适用（见下方说明）
        LSX_LIB::LockManager::LockGuard<std::mutex> lock(mtx); // 锁定互斥锁
        // 注意: 这个 send 方法不适用于典型的 UDP 服务器
        // 因为 ICommunication 接口没有提供目标地址。
        // 一个真正的 UDP 服务器需要从 receive 获取接收者地址，并使用 sendto 发送。
        LSX_LIB::LockManager::LockGuard<std::mutex> lock_err(g_error_mutex); // 锁定错误输出
        std::cerr << "[LIBLSX] UdpServer::send: This method is not typically used by a UDP server."
            << " A server needs the recipient address from receive() to use sendto." << std::endl;
        return false;
    }

    bool UdpServer::sendTo(const uint8_t* data, size_t size, const sockaddr_in& peer)
    {
        std::shared_ptr<detail::SocketSession> session;
        int timeout = -1;
        {
            std::lock_guard<std::mutex> lock(mtx);
            session = session_;
            timeout = sendTimeoutMs_;
        }
        if (!session || peer.sin_family != AF_INET || peer.sin_port == 0 ||
            size > 65507 || (!data && size))
        {
            std::lock_guard<std::mutex> error_lock(g_error_mutex);
            std::cerr << "[LIBLSX] UdpServer::sendTo: "
                      << (session ? "Invalid destination or datagram." : "Socket is closed.") << '\n';
            return false;
        }
        if (detail::sendDatagram(session, data, size, peer, timeout)) return true;
        std::lock_guard<std::mutex> error_lock(g_error_mutex);
        std::cerr << "[LIBLSX] UdpServer::sendTo failed: "
#ifdef _WIN32
                  << WSAGetLastError()
#else
                  << strerror(errno)
#endif
                  << std::endl;
        return false;
    }

    int UdpServer::receive(uint8_t* buffer, size_t size)
    {
        sockaddr_in peer{};
        return receiveDatagram(buffer, size, peer).legacyCount();
    }

    int UdpServer::receiveFrom(uint8_t* buffer, size_t size, sockaddr_in& peer)
    {
        return receiveDatagram(buffer, size, peer).legacyCount();
    }

    UdpReceive UdpServer::receiveDatagram(uint8_t* buffer, size_t size, sockaddr_in& peer)
    {
        std::unique_lock<std::mutex> lock(mtx);
        const auto session = session_;
        const int timeout = receiveTimeoutMs_;
        lock.unlock();
        return detail::readDatagram(session, buffer, size, peer, timeout);
    }

    void UdpServer::close()
    {
        LSX_LIB::LockManager::LockGuard<std::mutex> lock(mtx); // 锁定互斥锁

        detail::detach(session_, sockfd, false);
    }

    UdpServer::~UdpServer()
    {
        close(); // 确保在析构时调用 close
    }

    bool UdpServer::setSendTimeout(int timeout_ms)
    {
        std::lock_guard<std::mutex> lock(mtx);
        return detail::configureTimeout(sockfd, SO_SNDTIMEO, timeout_ms, sendTimeoutMs_);
    }

    bool UdpServer::setReceiveTimeout(int timeout_ms)
    {
        std::lock_guard<std::mutex> lock(mtx);
        return detail::configureTimeout(sockfd, SO_RCVTIMEO, timeout_ms, receiveTimeoutMs_);
    }
} // namespace LSX_LIB
