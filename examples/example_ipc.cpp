// Unix 域套接字示例。服务端先监听，客户端连接成功后服务端 accept。
#include "example_temp_file.h"
#include "IPC/IpcSocket.h"

#include <array>
#include <string>

namespace ipc = LSX_LIB::IPC;

int main() try
{
    example::TemporaryFile socket;
    example::check(std::remove(socket.path.c_str()) == 0, "释放临时文件以使用唯一套接字路径");
    ipc::IpcServer server(socket.path);
    example::check(server.create(), "创建本地监听套接字");
    example::check(server.setReceiveTimeout(500), "设置服务端接收超时");

    ipc::IpcClient client(socket.path);
    example::check(client.create() && server.acceptClient(), "建立并接受连接");
    example::check(server.isListening() && server.hasClient() && client.isConnected(), "查询连接状态");
    example::check(client.setReceiveTimeout(500), "设置客户端接收超时");

    // 流式套接字没有消息边界。这个示例使用固定的 3 字节消息来演示循环读取。
    const std::array<std::uint8_t, 3> message{'i', 'p', 'c'};
    example::check(client.send(message.data(), message.size()), "客户端发送");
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
    example::check(client.receive(&ack, 1) == 0, "无数据时接收超时");

    client.close();
    server.closeClient();
    example::check(!client.isConnected() && !server.hasClient() && server.isListening(),
                   "关闭客户端后继续监听");
    server.close();
    example::check(::access(socket.path.c_str(), F_OK) != 0, "关闭时清理套接字路径");
    std::cout << "IPC 双向回环、超时和路径清理验证通过\n";
    return 0;
}
catch (const std::exception& error)
{
    return example::fail(error);
}
