#include "UdpMulticast.h"
#include "UdpRead.h"
#include <cstring>
#include <limits>
#include <algorithm>

#include "SocketTimeout.h"

namespace LSX_LIB::DataTransfer
{
    UdpMulticast::UdpMulticast(const std::string& mcastIp, uint16_t port)
        : groupIp(mcastIp)
    {
#ifdef _WIN32
        // 明确引用初始化符号，避免静态链接器丢弃独立初始化单元。
        (void)detail::ensureWinsock();
#endif
        std::memset(&groupAddr, 0, sizeof(groupAddr));
        groupAddr.sin_family = AF_INET;
        groupAddr.sin_port = htons(port);
        // 使用 inet_pton
#ifdef _WIN32
    if (inet_pton(AF_INET, mcastIp.c_str(), &(groupAddr.sin_addr)) != 1) {
        addr_valid_ = false;
        LSX_LIB::LockManager::LockGuard<std::mutex> lock_err(g_error_mutex);
        std::cerr << "[LIBLSX] UdpMulticast::UdpMulticast: inet_pton failed for address " << mcastIp << ". Error: " << WSAGetLastError() << std::endl;
    }
#else
        if (inet_pton(AF_INET, mcastIp.c_str(), &(groupAddr.sin_addr)) != 1)
        {
            addr_valid_ = false;
            LSX_LIB::LockManager::LockGuard<std::mutex> lock_err(g_error_mutex);
            std::cerr << "[LIBLSX] UdpMulticast::UdpMulticast: inet_pton failed for address " << mcastIp << ". Error: " <<
                strerror(errno) << std::endl;
        }
#endif
    }

    bool UdpMulticast::create()
    {
#ifdef _WIN32
        if (!detail::ensureWinsock()) return false;
#endif
        LSX_LIB::LockManager::LockGuard<std::mutex> lock(mtx);
        if (!addr_valid_)
        {
            std::lock_guard<std::mutex> lock_err(g_error_mutex);
            std::cerr << "[LIBLSX] UdpMulticast::create: invalid multicast address (inet_pton failed in ctor)" << std::endl;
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
    std::cerr << "[LIBLSX] UdpMulticast::create: socket failed. Error: " << WSAGetLastError() << std::endl;
    return false;
  }
#else
        sockfd = socket(AF_INET, SOCK_DGRAM, 0);
        if (sockfd < 0)
        {
            LSX_LIB::LockManager::LockGuard<std::mutex> lock_err(g_error_mutex); // 锁定错误输出
            std::cerr << "[LIBLSX] UdpMulticast::create: socket failed. Error: " << strerror(errno) << std::endl;
            return false;
        }
#endif

        // 允许重用多播地址/端口
        int reuse = 1;
        if (setsockopt(sockfd, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&reuse), sizeof(reuse)) < 0)
        {
#ifdef _WIN32
    LSX_LIB::LockManager::LockGuard<std::mutex> lock_err(g_error_mutex); // 锁定错误输出
    std::cerr << "[LIBLSX] UdpMulticast::create: setsockopt(SO_REUSEADDR) failed. Error: " << WSAGetLastError() << std::endl;
#else
            LSX_LIB::LockManager::LockGuard<std::mutex> lock_err(g_error_mutex); // 锁定错误输出
            std::cerr << "[LIBLSX] UdpMulticast::create: setsockopt(SO_REUSEADDR) failed. Error: " << strerror(errno) <<
                std::endl;
#endif
            // 不是关键错误，但报告
        }
#ifdef _WIN32
  // 需要绑定到端口才能接收多播消息
  struct sockaddr_in localBindAddr;
  std::memset(&localBindAddr, 0, sizeof(localBindAddr));
  localBindAddr.sin_family = AF_INET;
  localBindAddr.sin_port = groupAddr.sin_port; // 绑定到多播端口
  localBindAddr.sin_addr.s_addr = htonl(INADDR_ANY); // 绑定到任何本地接口

  if (bind(sockfd, reinterpret_cast<struct sockaddr*>(&localBindAddr), sizeof(localBindAddr)) < 0) {
    LSX_LIB::LockManager::LockGuard<std::mutex> lock_err(g_error_mutex); // 锁定错误输出
    std::cerr << "[LIBLSX] UdpMulticast::create: bind failed. Error: " << WSAGetLastError() << std::endl;
    closeUnlocked(); // 已持有 mtx，走不加锁内部实现
    return false;
  }
#else
        // POSIX 系统通常需要绑定到多播端口才能接收
        struct sockaddr_in localBindAddr;
        std::memset(&localBindAddr, 0, sizeof(localBindAddr));
        localBindAddr.sin_family = AF_INET;
        localBindAddr.sin_port = groupAddr.sin_port; // 绑定到多播端口
        localBindAddr.sin_addr.s_addr = htonl(INADDR_ANY); // 绑定到任何本地接口

        if (bind(sockfd, reinterpret_cast<struct sockaddr*>(&localBindAddr), sizeof(localBindAddr)) < 0)
        {
            LSX_LIB::LockManager::LockGuard<std::mutex> lock_err(g_error_mutex); // 锁定错误输出
            std::cerr << "[LIBLSX] UdpMulticast::create: bind failed. Error: " << strerror(errno) << std::endl;
            closeUnlocked(); // 已持有 mtx，走不加锁内部实现
            return false;
        }
#endif


        // 加入多播组
#ifdef _WIN32
  struct ip_mreq mreq;
  mreq.imr_multiaddr.s_addr = groupAddr.sin_addr.s_addr;
  mreq.imr_interface.s_addr = htonl(INADDR_ANY); // 在任何接口上加入
  if (setsockopt(sockfd, IPPROTO_IP, IP_ADD_MEMBERSHIP,
    reinterpret_cast<const char*>(&mreq), sizeof(mreq)) == SOCKET_ERROR) {
    LSX_LIB::LockManager::LockGuard<std::mutex> lock_err(g_error_mutex); // 锁定错误输出
    std::cerr << "[LIBLSX] UdpMulticast::create: setsockopt(IP_ADD_MEMBERSHIP) failed. Error: " << WSAGetLastError() << std::endl;
    closeUnlocked(); // 已持有 mtx，走不加锁内部实现
    return false;
  }
#else
        struct ip_mreq mreq;
        mreq.imr_multiaddr.s_addr = groupAddr.sin_addr.s_addr;
        mreq.imr_interface.s_addr = htonl(INADDR_ANY); // 在任何接口上加入
        if (setsockopt(sockfd, IPPROTO_IP, IP_ADD_MEMBERSHIP,
                       &mreq, sizeof(mreq)) < 0)
        {
            const int error = errno; // Leave the actual join failure available to the caller.
            LSX_LIB::LockManager::LockGuard<std::mutex> lock_err(g_error_mutex);
            std::cerr << "[LIBLSX] UdpMulticast::create: setsockopt(IP_ADD_MEMBERSHIP) failed. Error: "
                      << strerror(error) << std::endl;
            closeUnlocked();
            errno = error;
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

    bool UdpMulticast::send(const uint8_t* data, size_t size)
    {
        LSX_LIB::LockManager::LockGuard<std::mutex> lock(mtx); // 锁定互斥锁

#ifdef _WIN32
        if (sockfd == INVALID_SOCKET)
#else
        if (sockfd < 0)
#endif
        {
            LSX_LIB::LockManager::LockGuard<std::mutex> lock_err(g_error_mutex); // 锁定错误输出
            std::cerr << "[LIBLSX] UdpMulticast::send: Socket not created or closed." << std::endl;
            return false;
        }

        // UDP 保留报文边界：包括长度为零的报文，每次调用只发一份。
        if ((!data && size != 0) || size > 65507u) return false;
        const char empty = 0;
        const auto sent = ::sendto(sockfd, data ? reinterpret_cast<const char*>(data) : &empty,
                                   static_cast<int>(size), 0,
                                   reinterpret_cast<const sockaddr*>(&groupAddr), sizeof(groupAddr));
        return sent >= 0 && static_cast<size_t>(sent) == size;
    }

    int UdpMulticast::receive(uint8_t* buffer, size_t size)
    {
        sockaddr_in peer{};
        return receiveDatagram(buffer, size, peer).legacyCount();
    }

    UdpReceive UdpMulticast::receiveDatagram(uint8_t* buffer, size_t size, sockaddr_in& peer)
    {
        std::unique_lock<std::mutex> lock(mtx);
        const auto session = session_;
        const int timeout = receiveTimeoutMs_;
        lock.unlock();
        return detail::readDatagram(session, buffer, size, peer, timeout);
    }

    void UdpMulticast::close()
    {
        LSX_LIB::LockManager::LockGuard<std::mutex> lock(mtx); // 锁定互斥锁
        closeUnlocked();
    }

    void UdpMulticast::closeUnlocked()
    {
        // 调用方已持有 mtx（close() 或 create() 错误路径），此处不可再加锁。

        if (sockfd != detail::invalidHandle) {
            ip_mreq request{};
            request.imr_multiaddr = groupAddr.sin_addr;
            request.imr_interface.s_addr = htonl(INADDR_ANY);
            ::setsockopt(sockfd, IPPROTO_IP, IP_DROP_MEMBERSHIP,
                         reinterpret_cast<const char*>(&request), sizeof(request));
        }
        detail::detach(session_, sockfd, false);
    }

    UdpMulticast::~UdpMulticast()
    {
        close(); // 确保在析构时调用 close
    }

    bool UdpMulticast::setSendTimeout(int timeout_ms)
    {
        std::lock_guard<std::mutex> lock(mtx);
        return detail::configureTimeout(sockfd, SO_SNDTIMEO, timeout_ms, sendTimeoutMs_);
    }

    bool UdpMulticast::setReceiveTimeout(int timeout_ms)
    {
        std::lock_guard<std::mutex> lock(mtx);
        return detail::configureTimeout(sockfd, SO_RCVTIMEO, timeout_ms, receiveTimeoutMs_);
    }
} // namespace LSX_LIB
