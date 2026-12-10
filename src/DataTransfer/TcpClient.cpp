#include "TcpClient.h"
#include <cstring> // 包含 memset
#include <limits> // 包含 numeric_limits
#include <algorithm> // 包含 std::min

#include "TcpSend.h"

namespace LSX_LIB::DataTransfer
{
    TcpClient::TcpClient(const std::string& ip, uint16_t port)
    {
        std::memset(&serverAddr, 0, sizeof(serverAddr));
        serverAddr.sin_family = AF_INET;
        serverAddr.sin_port = htons(port);
        // 使用 inet_pton
#ifdef _WIN32
    if (inet_pton(AF_INET, ip.c_str(), &(serverAddr.sin_addr)) != 1) {
        LSX_LIB::LockManager::LockGuard<std::mutex> lock_err(g_error_mutex);
        std::cerr << "[LIBLSX] TcpClient::TcpClient: inet_pton failed for address " << ip << ". Error: " << WSAGetLastError() << std::endl;
    }
#else
        if (inet_pton(AF_INET, ip.c_str(), &(serverAddr.sin_addr)) != 1)
        {
            LSX_LIB::LockManager::LockGuard<std::mutex> lock_err(g_error_mutex);
            std::cerr << "[LIBLSX] TcpClient::TcpClient: inet_pton failed for address " << ip << ". Error: " << strerror(errno)
                << std::endl;
        }
#endif
    }

    bool TcpClient::create()
    {
        LSX_LIB::LockManager::LockGuard<std::mutex> lock(mtx); // 锁定互斥锁

#ifdef _WIN32
        if (sockfd != INVALID_SOCKET) return true;
#else
        if (sockfd >= 0) return true;
#endif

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
                    sizeof(serverAddr)) < 0)
        {
#ifdef _WIN32
    LSX_LIB::LockManager::LockGuard<std::mutex> lock_err(g_error_mutex); // 锁定错误输出
    std::cerr << "[LIBLSX] TcpClient::create: connect failed. Error: " << WSAGetLastError() << std::endl;
    closesocket(sockfd); // 清理套接字
    sockfd = INVALID_SOCKET;
#else
            LSX_LIB::LockManager::LockGuard<std::mutex> lock_err(g_error_mutex); // 锁定错误输出
            std::cerr << "[LIBLSX] TcpClient::create: connect failed. Error: " << strerror(errno) << std::endl;
            ::close(sockfd); // 清理套接字
            sockfd = -1;
#endif
            return false;
        }
        return true;
    }

    bool TcpClient::send(const uint8_t* data, size_t size)
    {
        LSX_LIB::LockManager::LockGuard<std::mutex> lock(mtx); // 锁定互斥锁

#ifdef _WIN32
        if (sockfd == INVALID_SOCKET)
#else
        if (sockfd < 0)
#endif
        {
            LSX_LIB::LockManager::LockGuard<std::mutex> lock_err(g_error_mutex); // 锁定错误输出
            std::cerr << "[LIBLSX] TcpClient::send: Socket not created or closed." << std::endl;
            return false;
        }

        return detail::sendTcp(sockfd, data, size, "TcpClient::send");
    }

    int TcpClient::receive(uint8_t* buffer, size_t size)
    {
        // 修改了函数签名
        LSX_LIB::LockManager::LockGuard<std::mutex> lock(mtx); // 锁定互斥锁

#ifdef _WIN32
        if (sockfd == INVALID_SOCKET)
#else
        if (sockfd < 0)
#endif
        {
            LSX_LIB::LockManager::LockGuard<std::mutex> lock_err(g_error_mutex); // 锁定错误输出
            std::cerr << "[LIBLSX] TcpClient::receive: Socket not created or closed." << std::endl;
            return -1; // 指示错误
        }

        // TCP 接收读取当前可用的数据，最多读取 size 字节到缓冲区。
        // 它不保证读取到一个完整的“消息”。
        // 调用者需要循环调用并实现消息分帧（如果需要的话）。
        // 返回值约定：>0 成功（读取字节数），0 连接关闭，<0 错误。
        // 将 size 转换为 int，如果 size 过大可能溢出，此处假定 size 在 int 范围内
        int intSize = static_cast<int>(size);
        if (intSize < 0 || static_cast<size_t>(intSize) != size)
        {
            LSX_LIB::LockManager::LockGuard<std::mutex> lock_err(g_error_mutex);
            std::cerr << "[LIBLSX] TcpClient::receive: Buffer size too large for recv chunk size." << std::endl;
            return -1;
        }


        int received;
        do {
            received = ::recv(sockfd, reinterpret_cast<char*>(buffer),
                              intSize, 0);
#ifdef _WIN32
        } while (received < 0 && WSAGetLastError() == WSAEINTR);
#else
        } while (received < 0 && errno == EINTR);
#endif

        if (received < 0)
        {
#ifdef _WIN32
    int err = WSAGetLastError();
    // 处理超时/非阻塞错误
    if (err == WSAEWOULDBLOCK) {
            // LSX_LIB::LockManager::LockGuard<std::mutex> lock_err(g_error_mutex);
      // std::cerr << "TcpClient::receive: recv would block." << std::endl; // 非阻塞模式下当前无数据
            return 0; // 将无可读数据视为读取 0 字节
        }
    if (err == WSAETIMEDOUT) {
      // LSX_LIB::LockManager::LockGuard<std::mutex> lock_err(g_error_mutex);
      // std::cerr << "TcpClient::receive: Timed out." << std::endl; // 超时可能不是错误，取决于使用场景
      return 0; // 将超时视为读取 0 字节
    }
    {
            LSX_LIB::LockManager::LockGuard<std::mutex> lock_err(g_error_mutex); // 锁定错误输出
      std::cerr << "[LIBLSX] TcpClient::receive: recv failed. Error: " << err << std::endl;
        }
#else
            // 处理超时/非阻塞错误
            if (errno == EAGAIN || errno == EWOULDBLOCK)
            {
                // LSX_LIB::LockManager::LockGuard<std::mutex> lock_err(g_error_mutex);
                // std::cerr << "TcpClient::receive: recv would block/EAGAIN." << std::endl; // 非阻塞模式下当前无数据
                return 0; // 将无可读数据视为读取 0 字节
            }
            {
                LSX_LIB::LockManager::LockGuard<std::mutex> lock_err(g_error_mutex); // 锁定错误输出
                std::cerr << "[LIBLSX] TcpClient::receive: recv failed. Error: " << strerror(errno) << std::endl;
            }
#endif
            return -1; // 指示错误
        }
        // received == 0 表示连接被对端优雅关闭。
        return received; // 返回读取到的字节数 (>= 0)
    }

    void TcpClient::close()
    {
        LSX_LIB::LockManager::LockGuard<std::mutex> lock(mtx); // 锁定互斥锁

#ifdef _WIN32
        if (sockfd != INVALID_SOCKET)
#else
        if (sockfd >= 0)
#endif
        {
            // 先关闭发送和接收 (可选，但好的实践)
#ifdef _WIN32
    shutdown(sockfd, SD_BOTH); // 忽略错误，因为连接可能已经断开
    closesocket(sockfd);
    sockfd = INVALID_SOCKET; // 设置句柄为无效状态
#else
            shutdown(sockfd, SHUT_RDWR); // 忽略错误，因为连接可能已经断开
            ::close(sockfd);
            sockfd = -1; // 设置句柄为无效状态
#endif
            // WSACleanup 由 WinsockManager 处理
            // {
            //     std::lock_guard<std::mutex> lock_out(g_error_mutex); // 锁定输出
            //     std::cout << "TcpClient: Socket closed." << std::endl;
            // }
        }
    }

    TcpClient::~TcpClient()
    {
        close(); // 确保在析构时调用 close
    }

    bool TcpClient::setSendTimeout(int timeout_ms)
    {
        LSX_LIB::LockManager::LockGuard<std::mutex> lock(mtx); // 锁定互斥锁

#ifdef _WIN32
        if (sockfd == INVALID_SOCKET)
#else
        if (sockfd < 0)
#endif
            return false;

        return detail::setSocketTimeout(sockfd, SO_SNDTIMEO, timeout_ms);
    }

    bool TcpClient::setReceiveTimeout(int timeout_ms)
    {
        LSX_LIB::LockManager::LockGuard<std::mutex> lock(mtx); // 锁定互斥锁

#ifdef _WIN32
        if (sockfd == INVALID_SOCKET)
#else
        if (sockfd < 0)
#endif
            return false;

        return detail::setSocketTimeout(sockfd, SO_RCVTIMEO, timeout_ms);
    }
} // namespace LSX_LIB
