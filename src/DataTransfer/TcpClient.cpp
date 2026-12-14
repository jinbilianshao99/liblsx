#include "TcpClient.h"
#include "EndpointText.h"
#include "SocketSession.h"
#include <cstring> // 包含 memset
#include <limits> // 包含 numeric_limits
#include <algorithm> // 包含 std::min

#include "TcpSend.h"

namespace LSX_LIB::DataTransfer
{
    TcpClient::TcpClient(const std::string& ip, uint16_t port)
    {
#ifdef _WIN32
        // 明确引用初始化符号，避免静态链接器丢弃独立初始化单元。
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
#ifdef _WIN32
        if (!detail::ensureWinsock()) return false;
#endif
        LSX_LIB::LockManager::LockGuard<std::mutex> lock(mtx);
        if (!addrValid_) return false;

#ifdef _WIN32
        if (sockfd != INVALID_SOCKET) return true;
#else
        if (sockfd >= 0) return true;
#endif
        auto pending = std::make_shared<detail::SocketSession>();

#ifdef _WIN32
  sockfd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  if (sockfd == INVALID_SOCKET) {
    LSX_LIB::LockManager::LockGuard<std::mutex> lock_err(g_error_mutex); // 锁定错误输出
    std::cerr << "[LIBLSX] TcpClient::create: socket failed. Error: " << WSAGetLastError() << std::endl;
    return false;
  }
#else
        sockfd = socket(AF_INET, SOCK_STREAM, 0);
        if (sockfd < 0)
        {
            LSX_LIB::LockManager::LockGuard<std::mutex> lock_err(g_error_mutex); // 锁定错误输出
            std::cerr << "[LIBLSX] TcpClient::create: socket failed. Error: " << strerror(errno) << std::endl;
            return false;
        }
#endif

        if (connect(sockfd,
                    reinterpret_cast<struct sockaddr*>(&serverAddr),
                    sizeof(serverAddr)) < 0 ||
            !detail::applyTimeouts(sockfd, sendTimeoutMs_, receiveTimeoutMs_))
        {
#ifdef _WIN32
    LSX_LIB::LockManager::LockGuard<std::mutex> lock_err(g_error_mutex); // 锁定错误输出
    std::cerr << "[LIBLSX] TcpClient::create: connect or timeout configuration failed. Error: " << WSAGetLastError() << std::endl;
    closesocket(sockfd); // 清理套接字
    sockfd = INVALID_SOCKET;
#else
            LSX_LIB::LockManager::LockGuard<std::mutex> lock_err(g_error_mutex); // 锁定错误输出
            std::cerr << "[LIBLSX] TcpClient::create: connect or timeout configuration failed. Error: " << strerror(errno) << std::endl;
            ::close(sockfd); // 清理套接字
            sockfd = -1;
#endif
            return false;
        }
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

    int TcpClient::receive(uint8_t* buffer, size_t size)
    {
        std::unique_lock<std::mutex> lock(mtx);
        const auto session = session_;
        lock.unlock();
        return detail::receiveTcp(session, buffer, size);
    }

    void TcpClient::close()
    {
        std::lock_guard<std::mutex> lock(mtx);
        detail::detach(session_, sockfd, true);
    }

    TcpClient::~TcpClient()
    {
        close(); // 确保在析构时调用 close
    }

    bool TcpClient::setSendTimeout(int timeout_ms)
    {
        std::lock_guard<std::mutex> lock(mtx);
        return detail::configureTcpSend(session_, timeout_ms, sendTimeoutMs_);
    }

    bool TcpClient::setReceiveTimeout(int timeout_ms)
    {
        std::lock_guard<std::mutex> lock(mtx);
        return detail::configureTimeout(sockfd, SO_RCVTIMEO, timeout_ms, receiveTimeoutMs_);
    }
} // namespace LSX_LIB
