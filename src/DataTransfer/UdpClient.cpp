#include "UdpClient.h"
#include "UdpRead.h"
#include <cstring>
#include <limits>
#include <algorithm>

#include "SocketTimeout.h"

namespace LSX_LIB::DataTransfer
{
    UdpClient::UdpClient(const std::string& ip, uint16_t port)
    {
#ifdef _WIN32
        // 明确引用初始化符号，避免静态链接器丢弃独立初始化单元。
        (void)detail::ensureWinsock();
#endif
        std::memset(&serverAddr, 0, sizeof(serverAddr));
        serverAddr.sin_family = AF_INET;
        serverAddr.sin_port = htons(port);
        // 使用 inet_pton 获取更健壮的地址转换和潜在的 IPv6 支持 (尽管结构是 IPv4)
#ifdef _WIN32
    if (inet_pton(AF_INET, ip.c_str(), &(serverAddr.sin_addr)) != 1) {
        std::lock_guard<std::mutex> lock(g_error_mutex);
        addr_valid_ = false;
        std::cerr << "[LIBLSX] UdpClient::UdpClient: inet_pton failed for address " << ip << ". Error: " << WSAGetLastError() << std::endl;
    }
#else
        if (inet_pton(AF_INET, ip.c_str(), &(serverAddr.sin_addr)) != 1)
        {
            std::lock_guard<std::mutex> lock(g_error_mutex);
            addr_valid_ = false;
            std::cerr << "[LIBLSX] UdpClient::UdpClient: inet_pton failed for address " << ip << ". Error: " << strerror(errno)
                << std::endl;
        }
#endif
    }

    bool UdpClient::create()
    {
#ifdef _WIN32
        if (!detail::ensureWinsock()) return false;
#endif
        LSX_LIB::LockManager::LockGuard<std::mutex> lock(mtx);
        if (!addr_valid_)
        {
            std::lock_guard<std::mutex> lock_err(g_error_mutex);
            std::cerr << "[LIBLSX] UdpClient::create: invalid target address (inet_pton failed in ctor)" << std::endl;
            return false;
        } // 锁定互斥锁

#ifdef _WIN32
        if (sockfd != INVALID_SOCKET) return true;
#else
        if (sockfd >= 0) return true;
#endif
        auto pending = std::make_shared<detail::SocketSession>();

#ifdef _WIN32
  sockfd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  if (sockfd == INVALID_SOCKET) {
    LSX_LIB::LockManager::LockGuard<std::mutex> lock_err(g_error_mutex); // 锁定错误输出
    std::cerr << "[LIBLSX] UdpClient::create: socket failed. Error: " << WSAGetLastError() << std::endl;
    return false;
  }
#else
        sockfd = socket(AF_INET, SOCK_DGRAM, 0);
        if (sockfd < 0)
        {
            LSX_LIB::LockManager::LockGuard<std::mutex> lock_err(g_error_mutex); // 锁定错误输出
            std::cerr << "[LIBLSX] UdpClient::create: socket failed. Error: " << strerror(errno) << std::endl;
            return false;
        }
#endif
        if (!detail::applyTimeouts(sockfd, sendTimeoutMs_, receiveTimeoutMs_))
        {
            closeUnlocked();
            return false;
        }
        pending->handle = sockfd;
        session_ = std::move(pending);
        return true;
    }

    bool UdpClient::send(const uint8_t* data, size_t size)
    {
        LSX_LIB::LockManager::LockGuard<std::mutex> lock(mtx); // 锁定互斥锁

#ifdef _WIN32
        if (sockfd == INVALID_SOCKET)
#else
        if (sockfd < 0)
#endif
        {
            LSX_LIB::LockManager::LockGuard<std::mutex> lock_err(g_error_mutex); // 锁定错误输出
            std::cerr << "[LIBLSX] UdpClient::send: Socket not created or closed." << std::endl;
            return false;
        }

        // UDP 保留报文边界：包括长度为零的报文，每次调用只发一份。
        if ((!data && size != 0) || size > 65507u) return false;
        const char empty = 0;
        const auto sent = ::sendto(sockfd, data ? reinterpret_cast<const char*>(data) : &empty,
                                   static_cast<int>(size), 0,
                                   reinterpret_cast<const sockaddr*>(&serverAddr), sizeof(serverAddr));
        return sent >= 0 && static_cast<size_t>(sent) == size;
    }

    int UdpClient::receive(uint8_t* buffer, size_t size)
    {
        sockaddr_in peer{};
        return receiveDatagram(buffer, size, peer).legacyCount();
    }

    UdpReceive UdpClient::receiveDatagram(uint8_t* buffer, size_t size, sockaddr_in& peer)
    {
        std::unique_lock<std::mutex> lock(mtx);
        const auto session = session_;
        const int timeout = receiveTimeoutMs_;
        lock.unlock();
        return detail::readDatagram(session, buffer, size, peer, timeout);
    }

    void UdpClient::close()
    {
        LSX_LIB::LockManager::LockGuard<std::mutex> lock(mtx); // 锁定互斥锁
        closeUnlocked();
    }

    void UdpClient::closeUnlocked()
    {
        // 调用方已持有 mtx（close() 或 create() 错误路径），此处不可再加锁。
        detail::detach(session_, sockfd, false);
    }

    UdpClient::~UdpClient()
    {
        close(); // 确保在析构时调用 close
    }

    bool UdpClient::setSendTimeout(int timeout_ms)
    {
        std::lock_guard<std::mutex> lock(mtx);
        return detail::configureTimeout(sockfd, SO_SNDTIMEO, timeout_ms, sendTimeoutMs_);
    }

    bool UdpClient::setReceiveTimeout(int timeout_ms)
    {
        std::lock_guard<std::mutex> lock(mtx);
        return detail::configureTimeout(sockfd, SO_RCVTIMEO, timeout_ms, receiveTimeoutMs_);
    }
} // namespace LSX_LIB
