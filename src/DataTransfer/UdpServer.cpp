#include "UdpServer.h"
#include <cstring>
#include <limits>

#include "SocketTimeout.h"

namespace LSX_LIB::DataTransfer
{
    UdpServer::UdpServer(uint16_t port)
    {
        std::memset(&localAddr, 0, sizeof(localAddr));
        localAddr.sin_family = AF_INET;
        localAddr.sin_port = htons(port);
        localAddr.sin_addr.s_addr = htonl(INADDR_ANY); // 使用 htonl for INADDR_ANY
    }

    bool UdpServer::create()
    {
        LSX_LIB::LockManager::LockGuard<std::mutex> lock(mtx); // 锁定互斥锁

#ifdef _WIN32
        if (sockfd != INVALID_SOCKET) return true;
#else
        if (sockfd >= 0) return true;
#endif

#ifdef _WIN32
  sockfd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  if (sockfd == INVALID_SOCKET) {
    LSX_LIB::LockManager::LockGuard<std::mutex> lock_err(g_error_mutex); // 锁定错误输出
    std::cerr << "[LIBLSX] UdpServer::create: socket failed. Error: " << WSAGetLastError() << std::endl;
    return false;
  }
#else
        sockfd = socket(AF_INET, SOCK_DGRAM, 0);
        if (sockfd < 0)
        {
            LSX_LIB::LockManager::LockGuard<std::mutex> lock_err(g_error_mutex); // 锁定错误输出
            std::cerr << "[LIBLSX] UdpServer::create: socket failed. Error: " << strerror(errno) << std::endl;
            return false;
        }
#endif
        // 允许套接字地址重用
        int opt = 1;
        if (setsockopt(sockfd, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&opt), sizeof(opt)) < 0)
        {
#ifdef _WIN32
    LSX_LIB::LockManager::LockGuard<std::mutex> lock_err(g_error_mutex); // 锁定错误输出
    std::cerr << "[LIBLSX] UdpServer::create: setsockopt(SO_REUSEADDR) failed. Error: " << WSAGetLastError() << std::endl;
#else
            LSX_LIB::LockManager::LockGuard<std::mutex> lock_err(g_error_mutex); // 锁定错误输出
            std::cerr << "[LIBLSX] UdpServer::create: setsockopt(SO_REUSEADDR) failed. Error: " << strerror(errno) << std::endl;
#endif
            // 不是关键错误，但报告
        }

        if (bind(sockfd,
                 reinterpret_cast<struct sockaddr*>(&localAddr),
                 sizeof(localAddr)) < 0)
        {
#ifdef _WIN32
    LSX_LIB::LockManager::LockGuard<std::mutex> lock_err(g_error_mutex); // 锁定错误输出
    std::cerr << "[LIBLSX] UdpServer::create: bind failed. Error: " << WSAGetLastError() << std::endl;
    closesocket(sockfd); // 清理套接字
    sockfd = INVALID_SOCKET;
#else
            LSX_LIB::LockManager::LockGuard<std::mutex> lock_err(g_error_mutex); // 锁定错误输出
            std::cerr << "[LIBLSX] UdpServer::create: bind failed. Error: " << strerror(errno) << std::endl;
            ::close(sockfd); // 清理套接字
            sockfd = -1;
#endif
            return false;
        }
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
        std::lock_guard<std::mutex> lock(mtx);
#ifdef _WIN32
        const bool valid_socket = sockfd != INVALID_SOCKET;
#else
        const bool valid_socket = sockfd >= 0;
#endif
        if (!valid_socket || peer.sin_family != AF_INET || peer.sin_port == 0 ||
            size > 65507 || (!data && size))
        {
            std::lock_guard<std::mutex> error_lock(g_error_mutex);
            std::cerr << "[LIBLSX] UdpServer::sendTo: "
                      << (valid_socket ? "Invalid destination or datagram." : "Socket is closed.") << '\n';
            return false;
        }
        const char empty = 0;
        const auto sent = ::sendto(sockfd, data ? reinterpret_cast<const char*>(data) : &empty,
                                   static_cast<int>(size), 0,
                                   reinterpret_cast<const sockaddr*>(&peer), sizeof(peer));
        if (sent >= 0 && static_cast<size_t>(sent) == size) return true;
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
        return receiveFrom(buffer, size, peer);
    }

    int UdpServer::receiveFrom(uint8_t* buffer, size_t size, sockaddr_in& peer)
    {
        peer = {};
        // 修改了函数签名
        LSX_LIB::LockManager::LockGuard<std::mutex> lock(mtx); // 锁定互斥锁

#ifdef _WIN32
        if (sockfd == INVALID_SOCKET)
#else
        if (sockfd < 0)
#endif
        {
            LSX_LIB::LockManager::LockGuard<std::mutex> lock_err(g_error_mutex); // 锁定错误输出
            std::cerr << "[LIBLSX] UdpServer::receive: Socket not created or closed." << std::endl;
            return -1; // 指示错误
        }

        struct sockaddr_in clientAddr{};
        socklen_t addrLen = sizeof(clientAddr);
        // 接收一个数据报，并保存发送者的地址
        // 将 size 转换为 int，如果 size 过大可能溢出，此处假定 size 在 int 范围内
        int intSize = static_cast<int>(size);
        if (intSize < 0 || static_cast<size_t>(intSize) != size)
        {
            LSX_LIB::LockManager::LockGuard<std::mutex> lock_err(g_error_mutex);
            std::cerr << "[LIBLSX] UdpServer::receive: Buffer size too large for recvfrom chunk size." << std::endl;
            return -1;
        }

        int received;
        do {
            received = ::recvfrom(sockfd, reinterpret_cast<char*>(buffer),
                                  intSize, 0,
                                  reinterpret_cast<struct sockaddr*>(&clientAddr), &addrLen);
#ifdef _WIN32
        } while (received < 0 && WSAGetLastError() == WSAEINTR);
#else
        } while (received < 0 && errno == EINTR);
#endif

        if (received < 0)
        {
#ifdef _WIN32
    int err = WSAGetLastError();
    // 处理超时/非阻塞情况
    if (err == WSAETIMEDOUT) {
      // LSX_LIB::LockManager::LockGuard<std::mutex> lock_err(g_error_mutex);
      // std::cerr << "UdpServer::receive: recvfrom timed out." << std::endl; // 超时可能不是错误
      return 0; // 将超时视为读取 0 字节
    }
    if (err == WSAEWOULDBLOCK) {
            // LSX_LIB::LockManager::LockGuard<std::mutex> lock_err(g_error_mutex);
      // std::cerr << "UdpServer::receive: recvfrom would block." << std::endl; // 非阻塞模式下当前无数据
            return 0; // 将无可读数据视为读取 0 字节
        }
        {
            LSX_LIB::LockManager::LockGuard<std::mutex> lock_err(g_error_mutex); // 锁定错误输出
      std::cerr << "[LIBLSX] UdpServer::receive: recvfrom failed. Error: " << err << std::endl;
        }
#else
            // 处理超时/非阻塞情况
            if (errno == EAGAIN || errno == EWOULDBLOCK)
            {
                // LSX_LIB::LockManager::LockGuard<std::mutex> lock_err(g_error_mutex);
                // std::cerr << "UdpServer::receive: recvfrom would block/EAGAIN." << std::endl; // 非阻塞模式下当前无数据
                return 0; // 将无可读数据视为读取 0 字节
            }
            {
                LSX_LIB::LockManager::LockGuard<std::mutex> lock_err(g_error_mutex); // 锁定错误输出
                std::cerr << "[LIBLSX] UdpServer::receive: recvfrom failed. Error: " << strerror(errno) << std::endl;
            }
#endif
            return -1; // 指示错误
        }

        peer = clientAddr;
        return received;
    }

    void UdpServer::close()
    {
        LSX_LIB::LockManager::LockGuard<std::mutex> lock(mtx); // 锁定互斥锁

#ifdef _WIN32
        if (sockfd != INVALID_SOCKET)
#else
        if (sockfd >= 0)
#endif
        {
#ifdef _WIN32
    closesocket(sockfd);
    sockfd = INVALID_SOCKET; // 设置句柄为无效状态
#else
            ::close(sockfd);
            sockfd = -1; // 设置句柄为无效状态
#endif
            // WSACleanup 由 WinsockManager 处理
            // {
            //     std::lock_guard<std::mutex> lock_out(g_error_mutex); // 锁定输出
            //     std::cout << "UdpServer: Socket closed." << std::endl;
            // }
        }
    }

    UdpServer::~UdpServer()
    {
        close(); // 确保在析构时调用 close
    }

    bool UdpServer::setSendTimeout(int timeout_ms)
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

    bool UdpServer::setReceiveTimeout(int timeout_ms)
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
