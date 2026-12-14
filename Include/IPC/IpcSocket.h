/**
 * @file IpcSocket.h
 * @brief LIBLSX 工具库 - 本地进程间通信（IPC）模块
 * @details 提供 LSX_LIB::IPC 命名空间下基于 Unix domain socket 的本地进程间
 *          收发能力（POSIX 平台）：
 *  - IpcServer：监听 socket path，accept 单客户端，收发字节流
 *  - IpcClient：连接 socket path，收发字节流
 *
 * 设计要点：
 *  - 与 DataTransfer 的 ICommunication 相同的 create/send/receive/close 风格
 *  - RAII 管理 fd；服务端只清理由本实例创建且身份仍匹配的 socket 路径
 *  - receive 支持 SO_RCVTIMEO 超时（setReceiveTimeout）
 *  - 默认阻塞；非阻塞需求配合超时使用
 *
 * @author 连思鑫（jinbilianshao）
 * @date 2026-11-10
 * @version 1.0
 *
 * ### 使用示例
 * @code
 * // 服务端
 * LSX_LIB::IPC::IpcServer server("/tmp/lsx_demo.sock");
 * server.create();
 * server.acceptClient();
 * server.send(data, len);
 *
 * // 客户端
 * LSX_LIB::IPC::IpcClient client("/tmp/lsx_demo.sock");
 * client.create();
 * client.send(data, len);
 * int n = client.receive(buf, sizeof(buf));
 * @endcode
 
 *
 * ### 线程安全 (@thread_safety)
 * 同一连接的接收、发送各自串行，可全双工。close 可中断正在等待的 accept/收发；
 * 超时设置用于后续等待。先 close，再等待所有调用线程退出，最后销毁实例。
 */
#pragma once

#include <utility>
#include <memory>
#include <cstdint>
#include <mutex>
#include <string>

#include <sys/socket.h>
#include <sys/types.h>
#include <sys/un.h>
#include <unistd.h>

namespace LSX_LIB {
namespace IPC {

namespace detail { struct Socket; }

enum class ReceiveStatus { Data, Timeout, PeerWriteClosed, Error };

struct ReceiveResult {
    ReceiveStatus status = ReceiveStatus::Error;
    int bytes = 0; // Data 时有效
    int error = 0; // Error 时为系统 errno
};

struct SendResult {
    std::size_t bytes = 0; // 仅表示本端已交给内核的字节，不表示对端已处理
    int error = 0;         // 0 表示全部提交；超时为 ETIMEDOUT
    bool complete() const noexcept { return error == 0; }
};

/**
 * @class IpcServer
 * @brief Unix domain socket 服务端（单客户端模型，与 TcpServer 一致）
 */
class IpcServer
{
public:
    explicit IpcServer(std::string socket_path)
        : socket_path_(std::move(socket_path)) {}

    ~IpcServer() { close(); }

    IpcServer(const IpcServer&) = delete;
    IpcServer& operator=(const IpcServer&) = delete;

    /// @brief 在应用管理的目录绑定新路径；已有路径保留并返回失败
    bool create();

    /// @brief 已有客户端则立即返回 false 且不影响旧连接；否则等待接入（受超时设置影响）
    /// 同一监听器串行接入；调用时的有限超时覆盖排队和等待接入，不因后续设置而重置。
    bool acceptClient();

    /// @brief 向已连接客户端发送数据
    bool send(const std::uint8_t* data, std::size_t size);
    /// 与 send 相同的超时预算，额外返回累计进度和失败原因。
    SendResult sendWithProgress(const std::uint8_t* data, std::size_t size);

    /// @brief 从已连接客户端接收数据；返回字节数（0=对端关闭/超时，<0=错误）
    int receive(std::uint8_t* buffer, std::size_t size);
    /// 区分超时与对端结束写入。提供有效缓冲区且 size > 0。
    ReceiveResult receiveWithStatus(std::uint8_t* buffer, std::size_t size);

    /// @brief 关闭客户端连接（不影响继续 accept 下一个）
    void closeClient();

    /// @brief 关闭监听并清理 socket 文件
    void close();

    /// @brief 设置 accept/receive/send 超时毫秒（<=0 表示永久阻塞）
    bool setReceiveTimeout(int timeout_ms);

    bool isListening() const { std::lock_guard<std::mutex> lock(mtx_); return bool(listener_); }
    bool hasClient() const { std::lock_guard<std::mutex> lock(mtx_); return bool(connection_); }

private:
    void closeClientUnlocked();

    std::string socket_path_;
    std::shared_ptr<detail::Socket> listener_;
    std::shared_ptr<detail::Socket> connection_;
    int timeout_ms_ = -1;               // <0 永久阻塞
    dev_t socket_device_{};
    ino_t socket_inode_{};
    mutable std::mutex mtx_;            // 只保护连接状态，不跨阻塞 I/O 持锁
};

/**
 * @class IpcClient
 * @brief Unix domain socket 客户端
 */
class IpcClient
{
public:
    explicit IpcClient(std::string socket_path)
        : socket_path_(std::move(socket_path)) {}

    ~IpcClient() { close(); }

    IpcClient(const IpcClient&) = delete;
    IpcClient& operator=(const IpcClient&) = delete;

    /// @brief 连接服务端 socket path
    bool create();

    bool send(const std::uint8_t* data, std::size_t size);
    /// 与 send 相同的超时预算，额外返回累计进度和失败原因。
    SendResult sendWithProgress(const std::uint8_t* data, std::size_t size);
    int receive(std::uint8_t* buffer, std::size_t size);
    /// 区分超时与对端结束写入。提供有效缓冲区且 size > 0。
    ReceiveResult receiveWithStatus(std::uint8_t* buffer, std::size_t size);

    bool setReceiveTimeout(int timeout_ms);
    void close();

    bool isConnected() const { std::lock_guard<std::mutex> lock(mtx_); return bool(connection_); }

private:
    std::string socket_path_;
    std::shared_ptr<detail::Socket> connection_;
    int timeout_ms_ = -1;
    mutable std::mutex mtx_;
};

} // namespace IPC
} // namespace LSX_LIB
