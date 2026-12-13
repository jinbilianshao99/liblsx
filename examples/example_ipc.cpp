// Unix 域套接字示例。服务端先监听，客户端连接成功后服务端 accept。
#include "example_temp_file.h"
#include "IPC/IpcSocket.h"

#include <array>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <future>
#include <string>

namespace ipc = LSX_LIB::IPC;

// 独立检查内核是否允许在当前目录绑定和监听 AF_UNIX。
// 仅环境明确拒绝时返回 CTest 的跳过码，库函数失败始终按失败报告。
static int check_local_socket(const std::string& path)
{
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    example::check(path.size() < sizeof(address.sun_path), "路径长度");
    std::memcpy(address.sun_path, path.c_str(), path.size() + 1);
    const int fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) return errno;
    const bool bound = ::bind(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0;
    const int error = bound && ::listen(fd, 1) == 0 ? 0 : errno;
    ::close(fd);
    if (bound) ::unlink(path.c_str());
    return error;
}

int main() try
{
    example::TemporaryFile socket;
    example::check(std::remove(socket.path.c_str()) == 0, "释放临时文件以使用唯一套接字路径");
    const int error = check_local_socket(socket.path);
    if (error == EPERM || error == EACCES || error == EAFNOSUPPORT ||
        error == EPROTONOSUPPORT || error == EOPNOTSUPP || error == ENOSYS || error == EROFS)
    {
        std::cerr << "[ SKIP ] AF_UNIX socket/bind/listen: " << std::strerror(error) << '\n';
        return 77;
    }
    if (error) throw std::runtime_error(std::strerror(error));
    ipc::IpcServer server(socket.path);
    example::check(server.create(), "创建本地监听套接字");
    example::check(server.setReceiveTimeout(500), "设置服务端接收超时");

    ipc::IpcClient client(socket.path);
    example::check(client.create() && server.acceptClient(), "建立并接受连接");
    example::check(server.isListening() && server.hasClient() && client.isConnected(), "查询连接状态");
    example::check(client.setReceiveTimeout(500), "设置客户端接收超时");

    // 流式套接字没有消息边界。这个示例使用固定的 3 字节消息来演示循环读取。
    const std::array<std::uint8_t, 3> message{'i', 'p', 'c'};
    const auto sent = client.sendWithProgress(message.data(), message.size());
    example::check(sent.complete() && sent.bytes == message.size(), "客户端完整提交 3 字节");
    std::array<std::uint8_t, 3> buffer{};
    std::size_t offset = 0;
    while (offset < buffer.size()) {
        const int bytes = server.receive(buffer.data() + offset, buffer.size() - offset);
        example::check(bytes > 0, "服务端读完 3 字节");
        offset += static_cast<std::size_t>(bytes);
    }
    example::check(buffer == message, "收到约定的数据");
    std::uint8_t ack = 0x06;
    example::check(server.send(&ack, 1), "服务端回应");
    ack = 0;
    example::check(client.receive(&ack, 1) == 1 && ack == 0x06, "客户端收到回应");
    example::check(client.receiveWithStatus(&ack, 1).status == ipc::ReceiveStatus::Timeout,
                   "无数据时接收超时");

    client.close();
    example::check(server.receiveWithStatus(&ack, 1).status == ipc::ReceiveStatus::PeerWriteClosed,
                   "客户端已关闭发送方向");
    server.closeClient();
    example::check(!client.isConnected() && !server.hasClient() && server.isListening(),
                   "关闭客户端后继续监听");
    // 关闭监听器后，正在等待连接的线程会被唤醒，再等待该线程退出。
    using namespace std::chrono_literals;
    example::check(server.setReceiveTimeout(2000), "设置等待连接的上限");
    auto waiting = std::async(std::launch::async, [&] { return server.acceptClient(); });
    const auto pending = waiting.wait_for(30ms);
    const auto begin = std::chrono::steady_clock::now();
    server.close();
    example::check(!waiting.get() && pending == std::future_status::timeout &&
                   std::chrono::steady_clock::now() - begin < 1s, "关闭唤醒 accept");
    example::check(::access(socket.path.c_str(), F_OK) != 0, "关闭时清理套接字路径");
    std::cout << "IPC 双向回环、超时和路径清理验证通过\n";
    return 0;
}
catch (const std::exception& error)
{
    return example::fail(error);
}
