// 默认只使用本机回环与伪终端。只有显式 --group-send 才发送局域网广播和组播。
#include "example_check.h"
#include "DataTransfer/CommunicationFactory.h"
#include "DataTransfer/SerialPort.h"
#include "DataTransfer/TcpClient.h"
#include "DataTransfer/TcpServer.h"
#include "DataTransfer/UdpBroadcast.h"
#include "DataTransfer/UdpClient.h"
#include "DataTransfer/UdpMulticast.h"
#include "DataTransfer/UdpServer.h"

#include <algorithm>
#include <array>
#include <cstdlib>
#ifndef _WIN32
#include <fcntl.h>
#include <poll.h>
#include <unistd.h>
#endif
#include <memory>
#include <string>

namespace dt = LSX_LIB::DataTransfer;

static void demo_udp()
{
    dt::UdpServer server(0);
    example::check(server.setSendTimeout(1000) && server.setReceiveTimeout(1000) &&
                   server.create() && server.port(), "初始化 UDP 服务端");
    dt::UdpClient client("127.0.0.1", server.port());
    example::check(client.setSendTimeout(1000) && client.setReceiveTimeout(1000) &&
                   client.create(), "初始化 UDP 客户端");

    const std::array<std::uint8_t, 3> payload{'u', 'd', 'p'};
    example::check(client.send(payload.data(), payload.size()), "发送 UDP 数据报");
    std::array<std::uint8_t, 64> buffer{};
    sockaddr_in peer{};
    const auto received = server.receiveDatagram(buffer.data(), buffer.size(), peer);
    example::check(received.status == dt::UdpStatus::Complete && received.bytes == 3 &&
                   std::string(buffer.begin(), buffer.begin() + received.bytes) == "udp",
                   "服务端收到完整 UDP 数据报");

    // 保留这份报文的来源，避免把回复发给另一客户端。
    example::check(server.sendTo(payload.data(), payload.size(), peer), "UDP 服务端向来源回包");
    example::check(client.receive(buffer.data(), buffer.size()) == 3 &&
                   std::string(buffer.begin(), buffer.begin() + 3) == "udp", "UDP 客户端收到回复");

    // receiveFrom 返回 0 也可能是有效的零长度报文；超时会清空 peer。
    example::check(client.send(nullptr, 0), "发送 UDP 空报文");
    example::check(server.receiveFrom(buffer.data(), buffer.size(), peer) == 0 &&
                   peer.sin_family == AF_INET && peer.sin_port != 0, "UDP 空报文仍有来源");
    example::check(client.send(payload.data(), payload.size()) &&
                   server.receive(buffer.data(), buffer.size()) == 3, "不需要回包时可直接 receive");
    client.close();
    server.close();

}

static void demo_tcp()
{
    dt::TcpServer server(0);
    example::check(server.setSendTimeout(1000) && server.setReceiveTimeout(1000) &&
                   server.create() && server.port(), "TCP 服务端监听");
    // 工厂的最后一个参数配置收发超时，在 create() 时应用，不是连接超时。
    auto transport = dt::CommunicationFactory::create(
        dt::CommType::TCP_CLIENT, "127.0.0.1", server.port(), "", 0, 1000);
    example::check(transport != nullptr, "工厂创建 TCP 客户端");
    dt::ICommunication& client = *transport;
    example::check(client.create() && server.acceptConnection(1000), "连接并限时接受 TCP 客户端");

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
    server.close();
}

#ifndef _WIN32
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
#endif

// 仅在允许发送测试帧的隔离 IPv4 局域网显式运行；需要广播路由、组播网卡和本机回环。
static void demo_group_send()
{
    dt::UdpServer receiver(0);
    example::check(receiver.setReceiveTimeout(1500) && receiver.create() && receiver.port(),
                   "创建广播接收端");
    dt::UdpBroadcast broadcaster(receiver.port());
    example::check(broadcaster.setSendTimeout(1500) && broadcaster.create(), "启用 UDP 广播");
    constexpr std::array<std::uint8_t, 3> ping{'l', 's', 'x'};
    std::array<std::uint8_t, 16> buffer{};
    example::check(broadcaster.send(ping.data(), ping.size()), "发送广播");
    example::check(receiver.receive(buffer.data(), buffer.size()) == 3 &&
                   std::equal(ping.begin(), ping.end(), buffer.begin()), "收到本机广播");
    broadcaster.close();
    receiver.close();

    dt::UdpMulticast group("239.255.0.1", 39083);
    example::check(group.setSendTimeout(1500) && group.setReceiveTimeout(1500) && group.create(),
                   "加入组播组");
    buffer.fill(0);
    example::check(group.send(ping.data(), ping.size()) &&
                   group.receive(buffer.data(), buffer.size()) == 3 &&
                   std::equal(ping.begin(), ping.end(), buffer.begin()), "收发本机组播");
    group.close();
}

int main(int argc, char** argv) try
{
    if (argc == 2 && std::string(argv[1]) == "--group-send") {
        demo_group_send();
        std::cout << "局域网广播和组播收发验证通过\n";
        return 0;
    }
    example::check(argc == 1, "usage: example_datatransfer [--group-send]");
    demo_udp();
    demo_tcp();
    std::cout << "TCP/UDP 与通信工厂验证通过\n";
#ifndef _WIN32
    demo_serial();
    std::cout << "伪终端串口双向收发验证通过\n";
#else
    std::cout << "未运行 POSIX 伪终端串口演示；Windows 串口需另行实机验证\n";
#endif
    return 0;
}
catch (const std::exception& error)
{
    return example::fail(error);
}
