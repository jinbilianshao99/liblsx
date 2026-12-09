// 只和本机通信。UDP 每次接收一份数据报，TCP 按应用约定循环读满消息。
#include "example_check.h"
#include "DataTransfer/CommunicationFactory.h"
#include "DataTransfer/SerialPort.h"
#include "DataTransfer/TcpClient.h"
#include "DataTransfer/TcpServer.h"
#include "DataTransfer/UdpClient.h"
#include "DataTransfer/UdpServer.h"

#include <array>
#include <cstdlib>
#include <fcntl.h>
#include <memory>
#include <poll.h>
#include <string>
#include <unistd.h>

namespace dt = LSX_LIB::DataTransfer;

static void demo_udp()
{
    constexpr int port = 9001;
    dt::UdpServer server(port);
    dt::UdpClient client("127.0.0.1", port);
    example::check(server.create() && client.create(), "初始化 UDP");
    example::check(server.setReceiveTimeout(1000) && client.setReceiveTimeout(1000), "配置 UDP 接收超时");

    const std::array<std::uint8_t, 3> payload{'u', 'd', 'p'};
    example::check(client.send(payload.data(), payload.size()), "发送 UDP 数据报");
    std::array<std::uint8_t, 64> buffer{};
    sockaddr_in peer{};
    const int received = server.receiveFrom(buffer.data(), buffer.size(), peer);
    example::check(received == 3 && std::string(buffer.begin(), buffer.begin() + received) == "udp",
                   "服务端收到完整 UDP 数据报");

    // 保留这份报文的来源，避免把回复发给另一客户端。
    example::check(server.sendTo(payload.data(), payload.size(), peer), "UDP 服务端向来源回包");
    example::check(client.receive(buffer.data(), buffer.size()) == 3 &&
                   std::string(buffer.begin(), buffer.begin() + 3) == "udp", "UDP 客户端收到回复");
}

static void demo_tcp()
{
    constexpr int port = 9002;
    dt::TcpServer server(port);
    dt::TcpClient client("127.0.0.1", port);
    example::check(server.create(), "TCP 服务端监听");
    example::check(client.create() && server.acceptConnection(), "连接并接受 TCP 客户端");
    example::check(server.setReceiveTimeout(1000), "设置 TCP 接收超时");

    const std::array<std::uint8_t, 3> payload{'t', 'c', 'p'};
    example::check(client.send(payload.data(), payload.size()), "TCP 客户端发送");
    std::array<std::uint8_t, 3> received{};
    std::size_t offset = 0;
    while (offset < received.size()) {
        const int n = server.receive(received.data() + offset, received.size() - offset);
        example::check(n > 0, "TCP 服务端读完消息");
        offset += static_cast<std::size_t>(n);
    }
    example::check(received == payload, "TCP 数据内容一致");
    example::check(client.setReceiveTimeout(1000), "设置 TCP 客户端接收超时");
    std::uint8_t ack = 0x06;
    example::check(server.send(&ack, 1), "TCP 服务端回应");
    ack = 0;
    example::check(client.receive(&ack, 1) == 1 && ack == 0x06, "TCP 客户端收到回应");
    client.close();
    server.closeClientConnection();
}

static void demo_serial()
{
    // Linux 伪终端的主端模拟设备，从端交给 SerialPort。
    struct Terminal {
        int fd = ::posix_openpt(O_RDWR | O_NOCTTY);
        ~Terminal() { if (fd >= 0) ::close(fd); }
    } device;
    example::check(device.fd >= 0 && ::grantpt(device.fd) == 0 && ::unlockpt(device.fd) == 0,
                   "创建 Linux 伪终端");
    const char* path = ::ptsname(device.fd);
    example::check(path != nullptr, "取得串口设备路径");
    dt::SerialPort unsupported(path, 12345);
    example::check(!unsupported.create(), "拒绝不支持的 POSIX 波特率");
    dt::SerialPort serial(path, 115200);
    example::check(serial.create(), "配置并打开串口");

    std::uint8_t byte = 0xA5;
    example::check(::write(device.fd, &byte, 1) == 1, "模拟设备发送");
    byte = 0;
    example::check(serial.receive(&byte, 1) == 1 && byte == 0xA5, "串口收到设备字节");
    example::check(serial.send(&byte, 1), "串口发送");
    pollfd ready{device.fd, POLLIN, 0};
    byte = 0;
    example::check(::poll(&ready, 1, 1000) == 1 && (ready.revents & POLLIN) &&
                   ::read(device.fd, &byte, 1) == 1 && byte == 0xA5, "模拟设备收到回应");
    serial.close();
}

int main() try
{
    demo_udp();
    demo_tcp();
    demo_serial();

    std::unique_ptr<dt::ICommunication> transport =
        dt::CommunicationFactory::create(dt::CommType::TCP_CLIENT, "127.0.0.1", 9002);
    example::check(dynamic_cast<dt::TcpClient*>(transport.get()) != nullptr, "工厂创建对应的 TCP 客户端");
    std::cout << "TCP/UDP、本地伪终端串口与通信工厂验证通过\n";
    return 0;
}
catch (const std::exception& error)
{
    return example::fail(error);
}
