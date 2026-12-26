#include "UdpClient.h"
#include "EndpointText.h"
#include "UdpRead.h"
#include "SocketTimeout.h"
#include <algorithm>
#include <cstring>
#include <limits>

namespace LSX_LIB::DataTransfer
{
    UdpClient::UdpClient(const std::string& ip, uint16_t port)
    {
#ifdef _WIN32
        (void)detail::ensureWinsock();
#endif
        std::memset(&serverAddr, 0, sizeof(serverAddr));
        serverAddr.sin_family = AF_INET;
        serverAddr.sin_port = htons(port);
        addr_valid_ = port != 0 && detail::validEndpointText(ip) &&
                      inet_pton(AF_INET, ip.c_str(), &serverAddr.sin_addr) == 1;
    }

    bool UdpClient::createUnlocked(bool enableBroadcast)
    {
        if (!addr_valid_)
        {
            std::lock_guard<std::mutex> lock_err(g_error_mutex);
            std::cerr << "[LIBLSX] UdpClient::create: invalid destination IPv4 address or port (expected 1-65535)" << std::endl;
            return false;
        }

        if (sockfd != detail::invalidHandle) return true;
        auto pending = std::make_shared<detail::SocketSession>();
        if (!pending->wake.valid()) return false;

#ifdef _WIN32
        sockfd = detail::createSocket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (sockfd == INVALID_SOCKET) {
            std::lock_guard<std::mutex> lock_err(g_error_mutex);
            std::cerr << "[LIBLSX] UdpClient::create: socket failed. Error: " << WSAGetLastError() << std::endl;
            return false;
        }
        detail::disableUdpConnReset(sockfd);
        if (!detail::setSocketNonblocking(sockfd, true)) {
            closeUnlocked();
            return false;
        }
#else
        sockfd = detail::createSocket(AF_INET, SOCK_DGRAM, 0);
        if (sockfd < 0)
        {
            std::lock_guard<std::mutex> lock_err(g_error_mutex);
            std::cerr << "[LIBLSX] UdpClient::create: socket failed. Error: " << strerror(errno) << std::endl;
            return false;
        }
#endif
        if (enableBroadcast)
        {
            int opt = 1;
            if (::setsockopt(sockfd, SOL_SOCKET, SO_BROADCAST,
                             reinterpret_cast<const char*>(&opt), sizeof(opt)) < 0)
            {
                std::lock_guard<std::mutex> lock_err(g_error_mutex);
                std::cerr << "[LIBLSX] UdpBroadcast::create: setsockopt(SO_BROADCAST) failed. Error: "
#ifdef _WIN32
                          << WSAGetLastError()
#else
                          << strerror(errno)
#endif
                          << std::endl;
                closeUnlocked();
                return false;
            }
        }
        if (!detail::applyTimeouts(sockfd, sendTimeoutMs_, receiveTimeoutMs_))
        {
            closeUnlocked();
            return false;
        }
        pending->handle = sockfd;
        session_ = std::move(pending);
        return true;
    }

    bool UdpClient::create()
    {
#ifdef _WIN32
        if (!detail::ensureWinsock()) return false;
#endif
        LSX_LIB::LockManager::LockGuard<std::mutex> lock(mtx);
        return createUnlocked(false);
    }

    bool UdpClient::send(const uint8_t* data, size_t size)
    {
        std::shared_ptr<detail::SocketSession> session;
        sockaddr_in dest{};
        int timeout = -1;
        {
            std::lock_guard<std::mutex> lock(mtx);
            session = session_;
            dest = serverAddr;
            timeout = sendTimeoutMs_;
        }
        if (!session)
        {
            std::lock_guard<std::mutex> lock_err(g_error_mutex);
            std::cerr << "[LIBLSX] UdpClient::send: Socket not created or closed." << std::endl;
            return false;
        }
        return detail::sendDatagram(session, data, size, dest, timeout);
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
        LSX_LIB::LockManager::LockGuard<std::mutex> lock(mtx);
        closeUnlocked();
    }

    void UdpClient::closeUnlocked()
    {
        detail::detach(session_, sockfd, false);
    }

    UdpClient::~UdpClient()
    {
        close();
    }

    bool UdpClient::setSendTimeout(int timeout_ms)
    {
        std::lock_guard<std::mutex> lock(mtx);
        if (timeout_ms < -1) return false;
        return detail::configureTimeout(sockfd, SO_SNDTIMEO, timeout_ms, sendTimeoutMs_);
    }

    bool UdpClient::setReceiveTimeout(int timeout_ms)
    {
        std::lock_guard<std::mutex> lock(mtx);
        if (timeout_ms < -1) return false;
        return detail::configureTimeout(sockfd, SO_RCVTIMEO, timeout_ms, receiveTimeoutMs_);
    }
} // namespace LSX_LIB::DataTransfer
