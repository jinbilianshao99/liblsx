/**
 * @file test_datatransfer.cpp
 * @brief DataTransfer 模块深度测试：TCP 连接回环 / UDP 客户端-服务器 / 广播 / 多播 / 工厂
 */
#include "../tests/test_framework.h"

#include <chrono>
#include <cerrno>
#include <future>
#include <cstring>
#include <cstdlib>
#include <vector>

#include "CommunicationFactory.h"
#include "SerialPort.h"
#ifdef __linux__
#include <termios.h>
#include <sys/resource.h>
#include <unistd.h>
#include <poll.h>
#include <fcntl.h>
#endif
#include "TcpClient.h"
#include "TcpServer.h"
#include "UdpClient.h"
#include "UdpServer.h"
#include "UdpBroadcast.h"
#include "UdpMulticast.h"
#include "GlobalErrorMutex.h"
#include "../src/DataTransfer/TcpSend.h"

using namespace LSX_LIB;
using namespace std::chrono_literals;

LSX_TEST(Socket, RejectMissingWakeAndRetry) {
#ifdef __linux__
    // Leave one descriptor free: socket() fits, pipe2() cannot succeed.
    using namespace DataTransfer;
    rlimit old{};
    LSX_EXPECT_EQ(::getrlimit(RLIMIT_NOFILE, &old), 0);
    const int fd = ::open("/dev/null", O_RDONLY);
    LSX_EXPECT_TRUE(fd >= 0);
    ::close(fd);
    auto limit = old;
    limit.rlim_cur = static_cast<rlim_t>(fd + 1);
    struct RestoreLimit {
        rlimit original;
        ~RestoreLimit() { (void)::setrlimit(RLIMIT_NOFILE, &original); }
    } restore{old};
    LSX_EXPECT_EQ(::setrlimit(RLIMIT_NOFILE, &limit), 0);
    TcpServer tcp(0);
    UdpServer udp(0);
    UdpClient client("127.0.0.1", 1);
    LSX_EXPECT_TRUE(!tcp.create());
    LSX_EXPECT_TRUE(!udp.create());
    LSX_EXPECT_TRUE(!client.create());
    LSX_EXPECT_EQ(::setrlimit(RLIMIT_NOFILE, &old), 0);
    LSX_EXPECT_TRUE(tcp.create() && udp.create() && client.create());
#else
    LSX_SKIP("Linux RLIMIT_NOFILE required");
#endif
}

// ---------- TCP ----------

LSX_TEST(Tcp, ClientServerLoopback) {
    DataTransfer::TcpServer server(0);
    LSX_EXPECT_TRUE(server.setReceiveTimeout(3000) && server.setSendTimeout(3000));
    LSX_EXPECT_TRUE(server.create() && server.port());
    DataTransfer::TcpClient client("127.0.0.1", server.port());
    LSX_EXPECT_TRUE(client.setReceiveTimeout(3000) && client.setSendTimeout(3000));
    const std::string msg = "hello liblsx tcp";
    auto worker = std::async(std::launch::async, [&]() {
        LSX_EXPECT_TRUE(server.acceptConnection(3000));
        std::vector<uint8_t> payload(msg.size());
        size_t used = 0;
        while (used < payload.size()) {
            const int n = server.receive(payload.data() + used, payload.size() - used);
            LSX_EXPECT_TRUE(n > 0);
            used += static_cast<size_t>(n);
        }
        LSX_EXPECT_TRUE(server.send(payload.data(), payload.size()));
        server.close();
    });
    LSX_EXPECT_TRUE(client.create());
    LSX_EXPECT_TRUE(client.send(reinterpret_cast<const uint8_t*>(msg.data()), msg.size()));
    std::string echo;
    while (echo.size() < msg.size()) {
        uint8_t bytes[64]{};
        const int got = client.receive(bytes, sizeof(bytes));
        LSX_EXPECT_TRUE(got > 0);
        echo.append(reinterpret_cast<char*>(bytes), static_cast<size_t>(got));
    }
    worker.get();
    LSX_EXPECT_EQ(echo, msg);
    client.close();
}

LSX_TEST(Tcp, LargePayloadTransfer) {
    DataTransfer::TcpServer server(0);
    LSX_EXPECT_TRUE(server.setReceiveTimeout(3000) && server.create() && server.port());
    DataTransfer::TcpClient client("127.0.0.1", server.port());
    auto worker = std::async(std::launch::async, [&]() {
        LSX_EXPECT_TRUE(server.acceptConnection(3000));
        uint8_t buf[4096];
        size_t received = 0;
        while (true) {
            const int n = server.receive(buf, sizeof(buf));
            if (n <= 0) break;
            received += static_cast<size_t>(n);
        }
        server.close();
        return received;
    });
    LSX_EXPECT_TRUE(client.setSendTimeout(3000) && client.create());
    const std::vector<uint8_t> chunk(64 * 1024, 0x5A);
    const int reps = 16;
    for (int i = 0; i < reps; ++i) {
        LSX_EXPECT_TRUE(client.send(chunk.data(), chunk.size()));
    }
    client.close();
    LSX_EXPECT_EQ(worker.get(), chunk.size() * static_cast<size_t>(reps));
}

LSX_TEST(Tcp, ConnectToDeadPortFails) {
    DataTransfer::TcpServer server(0);
    LSX_EXPECT_TRUE(server.create() && server.port());
    DataTransfer::TcpClient client("127.0.0.1", server.port());
    server.close();
    LSX_EXPECT_TRUE(!client.create());
}

// ---------- UDP ----------

LSX_TEST(Udp, ClientServerRoundtrip) {
    auto server = DataTransfer::CommunicationFactory::create(
        DataTransfer::CommType::UDP_SERVER, "", 0, "", 0, 1000);
    auto* bound = dynamic_cast<DataTransfer::UdpServer*>(server.get());
    LSX_EXPECT_TRUE(bound && bound->create() && bound->port());
    auto client = DataTransfer::CommunicationFactory::create(
        DataTransfer::CommType::UDP_CLIENT, "127.0.0.1", bound->port());
    LSX_EXPECT_TRUE(client && client->create());
    std::string msg = "udp ping";
    LSX_EXPECT_TRUE(client->send(reinterpret_cast<const uint8_t*>(msg.data()), msg.size()));
    uint8_t buf[128] = {};
    int n = server->receive(buf, sizeof(buf));
    LSX_EXPECT_EQ(n, static_cast<int>(msg.size()));
    LSX_EXPECT_TRUE(std::memcmp(buf, msg.data(), msg.size()) == 0);
}

LSX_TEST(Udp, ExplicitRepliesKeepEachDatagramPeer) {
    DataTransfer::UdpServer server(0);
    LSX_EXPECT_TRUE(server.create() && server.port());
    DataTransfer::UdpClient first("127.0.0.1", server.port()), second("127.0.0.1", server.port());
    LSX_EXPECT_TRUE(first.create() && second.create());
    LSX_EXPECT_TRUE(server.setReceiveTimeout(1000) &&
                    first.setReceiveTimeout(1000) && second.setReceiveTimeout(1000));

    sockaddr_in first_peer{}, second_peer{};
    std::uint8_t value = 1;
    LSX_EXPECT_TRUE(first.send(&value, 1));
    LSX_EXPECT_EQ(server.receiveFrom(&value, 1, first_peer), 1);
    value = 2;
    LSX_EXPECT_TRUE(second.send(&value, 1));
    LSX_EXPECT_EQ(server.receiveFrom(&value, 1, second_peer), 1);

    value = 3;
    LSX_EXPECT_TRUE(server.sendTo(&value, 1, first_peer));
    value = 4;
    LSX_EXPECT_TRUE(server.sendTo(&value, 1, second_peer));
    LSX_EXPECT_EQ(first.receive(&value, 1), 1);
    LSX_EXPECT_EQ(value, 3);
    LSX_EXPECT_EQ(second.receive(&value, 1), 1);
    LSX_EXPECT_EQ(value, 4);
}

LSX_TEST(Udp, OversizedPacketRejectedGracefully) {
    DataTransfer::UdpServer server(0);
    LSX_EXPECT_TRUE(server.create() && server.port());
    auto client = DataTransfer::CommunicationFactory::create(
        DataTransfer::CommType::UDP_CLIENT, "127.0.0.1", server.port());
    LSX_EXPECT_TRUE(client && client->create());
    // 超过 sendto 单次上限的包，库内校验应拒绝并返回 false 而非崩溃
    std::vector<uint8_t> huge(10 * 1024 * 1024, 1);
    LSX_EXPECT_TRUE(!client->send(huge.data(), huge.size()));
}

LSX_TEST(Udp, DestinationValidationKeepsEphemeralBind) {
    using namespace DataTransfer;
    UdpClient noPort("127.0.0.1", 0);
    UdpBroadcast noBroadcastPort(0);
    UdpMulticast noGroupPort("239.255.0.1", 0);
    UdpClient truncated(std::string("127.0.0.1\0x", 11), 9000);
    UdpMulticast truncatedGroup(std::string("239.255.0.1\0x", 13), 9000);
    LSX_EXPECT_TRUE(!noPort.create() && !noBroadcastPort.create() && !noGroupPort.create());
    LSX_EXPECT_TRUE(!truncated.create() && !truncatedGroup.create());
    UdpClient highest("127.0.0.1", 65535);
    UdpServer ephemeral(0);
    LSX_EXPECT_TRUE(highest.create() && ephemeral.create() && ephemeral.port() != 0);
}

LSX_TEST(Udp, ReaderQueueUsesNewCallDeadline) {
    using namespace DataTransfer;
    UdpServer socket(0);
    LSX_EXPECT_TRUE(socket.setReceiveTimeout(1200) && socket.create());
    std::promise<void> started;
    auto ready = started.get_future();
    auto first = std::async(std::launch::async, [&] {
        std::uint8_t byte{};
        started.set_value();
        return socket.receive(&byte, 1);
    });
    LSX_EXPECT_EQ(ready.wait_for(1s), std::future_status::ready);
    LSX_EXPECT_EQ(first.wait_for(80ms), std::future_status::timeout);
    LSX_EXPECT_TRUE(socket.setReceiveTimeout(40));
    std::uint8_t byte{};
    sockaddr_in peer{};
    peer.sin_family = AF_INET;
    const auto start = std::chrono::steady_clock::now();
    const auto result = socket.receiveDatagram(&byte, 1, peer);
    const auto elapsed = std::chrono::steady_clock::now() - start;
    socket.close();
    LSX_EXPECT_EQ(result.status, UdpStatus::Timeout);
    LSX_EXPECT_EQ(peer.sin_family, 0);
    LSX_EXPECT_TRUE(elapsed >= 20ms && elapsed < 600ms);
    LSX_EXPECT_EQ(first.get(), -1);
}

// Also guard direct lsx_tests and per-file runs, which bypass CTest labels.
static void requireLanOptIn() {
    const auto* enabled = std::getenv("LSX_ENABLE_LAN_TESTS");
    if (!enabled || std::strcmp(enabled, "1") != 0)
        LSX_SKIP("LAN tests require explicit LSX_ENABLE_LAN_TESTS=1 on an isolated test network");
}

LSX_TEST(Udp, BroadcastSendSucceeds) {
    requireLanOptIn();
    auto bc = DataTransfer::CommunicationFactory::create(
        DataTransfer::CommType::UDP_BROADCAST, "255.255.255.255", 39084);
    LSX_EXPECT_TRUE(bc != nullptr);
    LSX_EXPECT_TRUE(bc->create());
    std::string msg = "broadcast hello";
    const bool sent = bc->send(reinterpret_cast<const uint8_t*>(msg.data()), msg.size());
#ifndef _WIN32
    if (!sent && errno == ENETUNREACH) LSX_SKIP("No IPv4 broadcast route (ENETUNREACH)");
#endif
    LSX_EXPECT_TRUE(sent);
}

LSX_TEST(Udp, MulticastJoinAndSend) {
    requireLanOptIn();
    auto mcast = DataTransfer::CommunicationFactory::create(
        DataTransfer::CommType::UDP_MULTICAST, "239.255.0.1", 39083);
    LSX_EXPECT_TRUE(mcast != nullptr);
    const bool joined = mcast->create();
#ifndef _WIN32
    if (!joined && errno == ENODEV) LSX_SKIP("No multicast interface for IP_ADD_MEMBERSHIP (ENODEV)");
#endif
    LSX_EXPECT_TRUE(joined);
    std::string msg = "multicast hello";
    LSX_EXPECT_TRUE(mcast->send(reinterpret_cast<const uint8_t*>(msg.data()), msg.size()));
}

LSX_TEST(Udp, ServerSendWithoutPeerIsRejected) {
    auto server = DataTransfer::CommunicationFactory::create(
        DataTransfer::CommType::UDP_SERVER, "", 0);
    LSX_EXPECT_TRUE(server && server->create());
    std::vector<uint8_t> data = {1, 2, 3};
    // UDP 服务器无目标地址，send 应按接口约定拒绝
    LSX_EXPECT_TRUE(!server->send(data.data(), data.size()));
}

LSX_TEST(Factory, SerialOnInvalidDeviceDoesNotCrash) {
    // SerialPort now supports millisecond timeouts; -2 is rejected cleanly.
    auto badTimeout = DataTransfer::CommunicationFactory::create(
        DataTransfer::CommType::SERIAL, "", 0, "/dev/null", 115200, -2);
    LSX_EXPECT_TRUE(!badTimeout);
    auto serial = DataTransfer::CommunicationFactory::create(
        DataTransfer::CommType::SERIAL, "", 0, "/dev/null", 115200, 100);
    LSX_EXPECT_TRUE(serial && !serial->create());
    auto device = DataTransfer::CommunicationFactory::create(
        DataTransfer::CommType::SERIAL, "", 0, "/definitely-not-a-device", 115200);
    LSX_EXPECT_TRUE(device && !device->create());
}

LSX_TEST(Factory, TcpTypeCreatesInstance) {
    auto c = DataTransfer::CommunicationFactory::create(
        DataTransfer::CommType::TCP_CLIENT, "127.0.0.1", 1);
    LSX_EXPECT_TRUE(c != nullptr);  // 工厂按类型返回正确实例
}

LSX_TEST(Udp, TimeoutsCanBeClearedAndSocketCanBeCreatedAgain) {
    DataTransfer::UdpServer server(0);
    LSX_EXPECT_TRUE(server.create() && server.create() && server.port());
    DataTransfer::UdpClient client("127.0.0.1", server.port());
    LSX_EXPECT_TRUE(client.create());
    LSX_EXPECT_TRUE(server.setSendTimeout(-1));
    LSX_EXPECT_TRUE(server.setReceiveTimeout(-1));
    LSX_EXPECT_TRUE(server.setReceiveTimeout(30));
    std::uint8_t received = 0;
    LSX_EXPECT_EQ(server.receive(&received, 1), 0);
    LSX_EXPECT_TRUE(server.setReceiveTimeout(0));
    LSX_EXPECT_TRUE(server.setReceiveTimeout(200));
    const std::uint8_t sent = 42;
    LSX_EXPECT_TRUE(client.send(&sent, 1));
    LSX_EXPECT_EQ(server.receive(&received, 1), 1);
    LSX_EXPECT_EQ(received, sent);
}

LSX_TEST(Tcp, InvalidAddressDoesNotConnect) {
    DataTransfer::TcpServer server(0);
    LSX_EXPECT_TRUE(server.create() && server.port());
    DataTransfer::TcpClient invalid("not-an-ip", server.port());
    LSX_EXPECT_TRUE(!invalid.create());
    DataTransfer::TcpClient embedded(std::string("127.0.0.1\0x", 11), server.port());
    LSX_EXPECT_TRUE(!embedded.create());
    LSX_EXPECT_TRUE(!server.acceptConnection(0));
}

LSX_TEST(Tcp, AcceptTimeoutCancelAndReuse) {
    DataTransfer::TcpServer server(0);
    LSX_EXPECT_EQ(server.port(), 0);
    LSX_EXPECT_TRUE(server.create() && server.port());
    const auto start = std::chrono::steady_clock::now();
    LSX_EXPECT_TRUE(!server.acceptConnection(40));
    LSX_EXPECT_TRUE(std::chrono::steady_clock::now() - start >= 20ms);
    auto wait = std::async(std::launch::async, [&] { return server.acceptConnection(2500); });
    LSX_EXPECT_TRUE(wait.wait_for(50ms) == std::future_status::timeout);
    const auto cancel = std::chrono::steady_clock::now();
    server.close();
    LSX_EXPECT_TRUE(!wait.get());
    LSX_EXPECT_TRUE(std::chrono::steady_clock::now() - cancel < 1500ms);
    LSX_EXPECT_EQ(server.port(), 0);
    LSX_EXPECT_TRUE(server.create());
    DataTransfer::TcpClient client("127.0.0.1", server.port());
    LSX_EXPECT_TRUE(client.create() && server.acceptConnection(1000));
}

LSX_TEST(Factory, TcpTimeoutSurvivesReaccept) {
    using namespace DataTransfer;
    auto transport = CommunicationFactory::create(CommType::TCP_SERVER, "", 0, "", 0, 50);
    auto* server = dynamic_cast<TcpServer*>(transport.get());
    LSX_EXPECT_TRUE(server && server->create());
    auto client = CommunicationFactory::create(CommType::TCP_CLIENT, "127.0.0.1", server->port(), "", 0, 50);
    LSX_EXPECT_TRUE(client);
    for (int i = 0; i < 2; ++i) {
        LSX_EXPECT_TRUE(client->create() && server->acceptConnection(1000));
        uint8_t byte = 0;
        const auto start = std::chrono::steady_clock::now();
        LSX_EXPECT_EQ(server->receive(&byte, 1), 0);
        LSX_EXPECT_EQ(client->receive(&byte, 1), 0);
        LSX_EXPECT_TRUE(std::chrono::steady_clock::now() - start >= 50ms);
        byte = 42;
        LSX_EXPECT_TRUE(client->send(&byte, 1) && server->receive(&byte, 1) == 1);
        server->closeClientConnection();
        client->close();
    }
}

LSX_TEST(Factory, UdpTimeoutSurvivesRecreate) {
    using namespace DataTransfer;
    auto transport = CommunicationFactory::create(CommType::UDP_SERVER, "", 0, "", 0, 50);
    auto* server = dynamic_cast<UdpServer*>(transport.get());
    LSX_EXPECT_TRUE(server);
    for (int i = 0; i < 2; ++i) {
        LSX_EXPECT_TRUE(server->create() && server->port());
        uint8_t byte = 0;
        const auto start = std::chrono::steady_clock::now();
        LSX_EXPECT_EQ(server->receive(&byte, 1), 0);
        LSX_EXPECT_TRUE(std::chrono::steady_clock::now() - start >= 25ms);
        server->close();
        LSX_EXPECT_EQ(server->port(), 0);
    }
}

LSX_TEST(Udp, EmptyDatagramIsNotTimeout) {
    DataTransfer::UdpServer server(0);
    LSX_EXPECT_TRUE(server.setReceiveTimeout(150) && server.create());
    DataTransfer::UdpClient client("127.0.0.1", server.port());
    LSX_EXPECT_TRUE(client.setReceiveTimeout(500) && client.create());
    LSX_EXPECT_TRUE(!client.send(nullptr, 1));
    LSX_EXPECT_TRUE(client.send(nullptr, 0));
    sockaddr_in peer{};
    std::uint8_t value = 0;
    LSX_EXPECT_EQ(server.receiveFrom(&value, 1, peer), 0);
    LSX_EXPECT_TRUE(peer.sin_family == AF_INET && peer.sin_port != 0);
    LSX_EXPECT_TRUE(server.sendTo(nullptr, 0, peer));
    const std::uint8_t marker = 42;
    LSX_EXPECT_TRUE(server.sendTo(&marker, 1, peer));
    LSX_EXPECT_EQ(client.receive(&value, 1), 0);
    LSX_EXPECT_EQ(client.receive(&value, 1), 1);
    LSX_EXPECT_EQ(value, marker);
    LSX_EXPECT_EQ(server.receiveFrom(&value, 1, peer), 0);
    LSX_EXPECT_TRUE(peer.sin_family == 0 && peer.sin_port == 0);
}

LSX_TEST(Udp, CompleteTruncatedTimeoutAndZeroCapacity) {
    using namespace DataTransfer;
    UdpServer server(0);
    LSX_EXPECT_TRUE(server.setReceiveTimeout(200) && server.create());
    UdpClient client("127.0.0.1", server.port());
    LSX_EXPECT_TRUE(client.setReceiveTimeout(300) && client.create());
    const std::uint8_t sent[]{1, 2, 3};
    std::uint8_t buffer[3]{};
    sockaddr_in source{};
    LSX_EXPECT_TRUE(client.send(sent, sizeof(sent)));
    LSX_EXPECT_EQ(server.receiveFrom(buffer, 0, source), -1);
    LSX_EXPECT_EQ(source.sin_family, 0);
    // Refusing zero capacity must not consume the waiting packet.
    const auto complete = server.receiveDatagram(buffer, sizeof(buffer), source);
    LSX_EXPECT_EQ(complete.status, UdpStatus::Complete);
    LSX_EXPECT_EQ(complete.bytes, 3);
    LSX_EXPECT_TRUE(std::memcmp(sent, buffer, 3) == 0);
    const auto clientAddress = source;
    LSX_EXPECT_TRUE(client.send(sent, sizeof(sent)));
    LSX_EXPECT_EQ(server.receiveDatagram(buffer, 2, source).status, UdpStatus::Truncated);
    LSX_EXPECT_EQ(source.sin_family, 0);
    LSX_EXPECT_TRUE(client.send(sent, sizeof(sent)));
    LSX_EXPECT_EQ(server.receiveFrom(buffer, 2, source), -1);
    LSX_EXPECT_TRUE(server.sendTo(sent, 3, clientAddress));
    LSX_EXPECT_EQ(client.receiveDatagram(buffer, 2, source).status, UdpStatus::Truncated);
    LSX_EXPECT_TRUE(server.sendTo(nullptr, 0, clientAddress));
    const auto empty = client.receiveDatagram(buffer, 1, source);
    LSX_EXPECT_EQ(empty.status, UdpStatus::Complete);
    LSX_EXPECT_EQ(empty.bytes, 0);
    LSX_EXPECT_TRUE(source.sin_family == AF_INET);
    LSX_EXPECT_EQ(server.receiveDatagram(buffer, 1, source).status, UdpStatus::Timeout);
    LSX_EXPECT_EQ(source.sin_family, 0);
}

LSX_TEST(Tcp, ReceiveAllowsReplyCloseAndReuse) {
    using namespace DataTransfer;
    TcpServer server(0);
    LSX_EXPECT_TRUE(server.setReceiveTimeout(2500) && server.create());
    TcpClient client("127.0.0.1", server.port());
    LSX_EXPECT_TRUE(client.setReceiveTimeout(2500) && client.setSendTimeout(250));
    LSX_EXPECT_TRUE(client.create() && server.acceptConnection(1000));
    auto pending = std::async(std::launch::async, [&] {
        std::uint8_t b = 0;
        return client.receive(&b, 1);
    });
    LSX_EXPECT_EQ(pending.wait_for(30ms), std::future_status::timeout);
    const auto begin = std::chrono::steady_clock::now();
    const std::uint8_t request = 7;
    std::uint8_t answer = 0;
    LSX_EXPECT_TRUE(client.send(&request, 1));
    LSX_EXPECT_TRUE(server.receive(&answer, 1) == 1 && answer == request);
    client.close();
    LSX_EXPECT_TRUE(pending.get() <= 0);
    LSX_EXPECT_TRUE(std::chrono::steady_clock::now() - begin < 1500ms);
    server.closeClientConnection();
    LSX_EXPECT_TRUE(client.create() && server.acceptConnection(1000));
    auto incoming = std::async(std::launch::async, [&] {
        std::uint8_t b = 0;
        return server.receive(&b, 1);
    });
    LSX_EXPECT_EQ(incoming.wait_for(30ms), std::future_status::timeout);
    LSX_EXPECT_TRUE(server.send(&request, 1) && client.receive(&answer, 1) == 1);
    LSX_EXPECT_TRUE(client.send(&answer, 1));
    LSX_EXPECT_EQ(incoming.get(), 1);
}

LSX_TEST(Udp, CloseDuringReadAndReopen) {
    using namespace DataTransfer;
    UdpServer server(0);
    LSX_EXPECT_TRUE(server.setReceiveTimeout(2500) && server.create());
    std::promise<void> started;
    auto ready = started.get_future();
    auto interrupted = std::async(std::launch::async, [&] {
        std::uint8_t b = 0;
        started.set_value();
        return server.receive(&b, 1);
    });
    // A wait timeout alone does not mean the worker has started. Do not let
    // a late first receive attach to a new socket: close, drain, then reuse.
    LSX_EXPECT_EQ(ready.wait_for(1000ms), std::future_status::ready);
    LSX_EXPECT_EQ(interrupted.wait_for(30ms), std::future_status::timeout);
    server.close();
    LSX_EXPECT_EQ(interrupted.wait_for(1000ms), std::future_status::ready);
    LSX_EXPECT_EQ(interrupted.get(), -1);
    LSX_EXPECT_TRUE(server.create());
    UdpClient client("127.0.0.1", server.port());
    std::uint8_t b = 1;
    LSX_EXPECT_TRUE(client.create() && client.send(&b, 1));
    LSX_EXPECT_EQ(server.receive(&b, 1), 1);
}

LSX_TEST(Factory, SerialDefaultPreservesRate) {
#ifdef __linux__
    struct Fd {
        int value;
        ~Fd() { if (value >= 0) ::close(value); }
    } master{::posix_openpt(O_RDWR | O_NOCTTY)};
    LSX_EXPECT_TRUE(master.value >= 0 && ::grantpt(master.value) == 0 && ::unlockpt(master.value) == 0);
    const char* path = ::ptsname(master.value);
    LSX_EXPECT_TRUE(path != nullptr);
    Fd slave{::open(path, O_RDWR | O_NOCTTY)};
    termios settings{};
    LSX_EXPECT_TRUE(slave.value >= 0 && ::tcgetattr(slave.value, &settings) == 0);
    LSX_EXPECT_TRUE(::cfsetispeed(&settings, B9600) == 0 && ::cfsetospeed(&settings, B9600) == 0);
    LSX_EXPECT_TRUE(::tcsetattr(slave.value, TCSANOW, &settings) == 0);
    auto rate = [&] {
        LSX_EXPECT_EQ(::tcgetattr(slave.value, &settings), 0);
        return ::cfgetospeed(&settings);
    };
    using namespace DataTransfer;
    auto serial = CommunicationFactory::create(CommType::SERIAL, "", 0, path);
    LSX_EXPECT_TRUE(serial && serial->create());
    LSX_EXPECT_EQ(rate(), B9600);
    serial->close();
    LSX_EXPECT_EQ(rate(), B9600);
    SerialPort explicitRate(path, 115200);
    LSX_EXPECT_TRUE(explicitRate.create());
    LSX_EXPECT_EQ(rate(), B115200);
    explicitRate.close();
    LSX_EXPECT_EQ(rate(), B9600);
    SerialPort truncated(std::string(path) + '\0' + "ignored", 115200);
    LSX_EXPECT_TRUE(!truncated.create());
    LSX_EXPECT_EQ(rate(), B9600);
    SerialPort unsupported(path, 12345);
    LSX_EXPECT_TRUE(!unsupported.create());
    LSX_EXPECT_EQ(rate(), B9600);
#else
    LSX_SKIP("Linux PTY required");
#endif
}

LSX_TEST(Serial, BackpressureAllowsReadCloseAndReuse) {
#ifdef __linux__
    struct Fd {
        int value;
        ~Fd() { if (value >= 0) ::close(value); }
    } master{::posix_openpt(O_RDWR | O_NOCTTY | O_NONBLOCK)};
    LSX_EXPECT_TRUE(master.value >= 0 && ::grantpt(master.value) == 0 && ::unlockpt(master.value) == 0);
    const char* path = ::ptsname(master.value);
    LSX_EXPECT_TRUE(path != nullptr);
    Fd slave{::open(path, O_RDWR | O_NOCTTY)};
    termios original{};
    LSX_EXPECT_TRUE(slave.value >= 0 && ::tcgetattr(slave.value, &original) == 0);
    DataTransfer::SerialPort port(path, 115200);
    LSX_EXPECT_TRUE(port.create());
    std::uint8_t marker = 0x5A;
    std::uint8_t received = 0;
    const auto start = std::chrono::steady_clock::now();
    LSX_EXPECT_EQ(port.receive(&received, 1), 0);
    LSX_EXPECT_TRUE(std::chrono::steady_clock::now() - start >= 60ms);

    std::vector<std::uint8_t> full(128 * 1024, 0xA5);
    auto sending = std::async(std::launch::async, [&] { return port.send(full.data(), full.size()); });
    pollfd ready{master.value, POLLIN, 0};
    const bool pending = ::poll(&ready, 1, 1000) > 0 && (ready.revents & POLLIN) &&
                         sending.wait_for(40ms) == std::future_status::timeout;
    // Leave the master undrained. A blocked write cannot monopolize receive/close.
    const bool reply = ::write(master.value, &marker, 1) == 1 &&
                       port.receive(&received, 1) == 1 && received == marker;
    const auto closing = std::chrono::steady_clock::now();
    port.close();
    LSX_EXPECT_TRUE(std::chrono::steady_clock::now() - closing < 1s);
    LSX_EXPECT_TRUE(pending && reply && !sending.get());
    termios restored{};
    LSX_EXPECT_EQ(::tcgetattr(slave.value, &restored), 0);
    LSX_EXPECT_EQ(restored.c_lflag, original.c_lflag);
    LSX_EXPECT_EQ(::cfgetospeed(&restored), ::cfgetospeed(&original));
    LSX_EXPECT_TRUE(port.create());
    marker = 0;
    LSX_EXPECT_TRUE(::write(master.value, &marker, 1) == 1);
    LSX_EXPECT_TRUE(port.receive(&received, 1) == 1 && received == marker);
    port.close();
#else
    LSX_SKIP("Linux PTY required");
#endif
}

LSX_TEST(Serial, PartialWritesPreserveBinaryStream) {
#ifdef __linux__
    struct Fd {
        int value;
        ~Fd() { if (value >= 0) ::close(value); }
    } master{::posix_openpt(O_RDWR | O_NOCTTY | O_NONBLOCK)};
    LSX_EXPECT_TRUE(master.value >= 0 && ::grantpt(master.value) == 0 && ::unlockpt(master.value) == 0);
    const char* path = ::ptsname(master.value);
    LSX_EXPECT_TRUE(path != nullptr);
    DataTransfer::SerialPort port(path, 115200);
    LSX_EXPECT_TRUE(port.create());
    std::vector<std::uint8_t> data(128 * 1024), copy(data.size());
    for (std::size_t i = 0; i < data.size(); ++i) data[i] = static_cast<std::uint8_t>(i);
    auto sending = std::async(std::launch::async, [&] { return port.send(data.data(), data.size()); });
    const bool parked = sending.wait_for(180ms) == std::future_status::timeout;
    pollfd ready{master.value, POLLIN, 0};
    std::size_t total = 0;
    while (total < copy.size() && ::poll(&ready, 1, 1000) > 0 && (ready.revents & POLLIN)) {
        const auto n = ::read(master.value, copy.data() + total, copy.size() - total);
        if (n <= 0) break;
        total += static_cast<std::size_t>(n);
    }
    if (total != copy.size()) port.close();
    LSX_EXPECT_TRUE(sending.get() && parked && total == copy.size() && copy == data);
#else
    LSX_SKIP("Linux PTY required");
#endif
}

LSX_TEST(Tcp, LocalCloseReturnsNegativeOneFromReceive) {
    DataTransfer::TcpServer server(0);
    LSX_EXPECT_TRUE(server.create());
    const uint16_t port = server.port();
    LSX_EXPECT_TRUE(port != 0);
    auto accepting = std::async(std::launch::async, [&] { return server.acceptConnection(2000); });
    DataTransfer::TcpClient client("127.0.0.1", port);
    LSX_EXPECT_TRUE(client.create());
    LSX_EXPECT_TRUE(accepting.get());
    auto receiving = std::async(std::launch::async, [&] {
        std::uint8_t byte = 0;
        return client.receive(&byte, 1);
    });
    const auto pending = receiving.wait_for(40ms);
    client.close();
    LSX_EXPECT_EQ(pending, std::future_status::timeout);
    LSX_EXPECT_EQ(receiving.get(), -1);
}

LSX_TEST(Tcp, ConnectWithTimeoutAndReceiveWithStatus) {
    DataTransfer::TcpServer server(0);
    LSX_EXPECT_TRUE(server.create() && server.port());
    LSX_EXPECT_TRUE(server.setReceiveTimeout(80));
    DataTransfer::TcpClient client("127.0.0.1", server.port());
    LSX_EXPECT_TRUE(client.setReceiveTimeout(80));
    auto accepting = std::async(std::launch::async, [&] { return server.acceptConnection(2000); });
    LSX_EXPECT_TRUE(client.connect(1000));
    LSX_EXPECT_TRUE(accepting.get());

    // Timeout status
    std::uint8_t buf[16]{};
    auto t = client.receiveWithStatus(buf, sizeof(buf));
    LSX_EXPECT_EQ(t.status, DataTransfer::TcpStatus::Timeout);

    // Data status
    const std::uint8_t msg[] = {0x11, 0x22, 0x33};
    LSX_EXPECT_TRUE(server.send(msg, sizeof(msg)));
    auto d = client.receiveWithStatus(buf, sizeof(buf));
    LSX_EXPECT_EQ(d.status, DataTransfer::TcpStatus::Data);
    LSX_EXPECT_EQ(d.bytes, 3);
    LSX_EXPECT_TRUE(std::memcmp(buf, msg, 3) == 0);

    // PeerClosed status
    server.closeClientConnection();
    auto closed = client.receiveWithStatus(buf, sizeof(buf));
    LSX_EXPECT_EQ(closed.status, DataTransfer::TcpStatus::PeerClosed);
    client.close();
}

LSX_TEST(Serial, ConfigAndReceiveTimeoutOnPty) {
#ifdef __linux__
    struct Fd {
        int value;
        ~Fd() { if (value >= 0) ::close(value); }
    } master{::posix_openpt(O_RDWR | O_NOCTTY | O_NONBLOCK)};
    LSX_EXPECT_TRUE(master.value >= 0 && ::grantpt(master.value) == 0 && ::unlockpt(master.value) == 0);
    const char* path = ::ptsname(master.value);
    LSX_EXPECT_TRUE(path != nullptr);
    DataTransfer::SerialConfig cfg;
    cfg.baudRate = 115200;
    cfg.dataBits = 7;
    cfg.parity = DataTransfer::Parity::Even;
    cfg.stopBits = DataTransfer::StopBits::Two;
    DataTransfer::SerialPort port(path, cfg);
    LSX_EXPECT_TRUE(port.setReceiveTimeout(-2) == false);
    LSX_EXPECT_TRUE(port.setReceiveTimeout(50));
    LSX_EXPECT_TRUE(port.create());
    std::uint8_t b = 0;
    const auto start = std::chrono::steady_clock::now();
    LSX_EXPECT_EQ(port.receive(&b, 1), 0);
    const auto elapsed = std::chrono::steady_clock::now() - start;
    LSX_EXPECT_TRUE(elapsed >= 30ms && elapsed < 500ms);
    port.close();
#else
    LSX_SKIP("Linux PTY required");
#endif
}

LSX_TEST(Tcp, BusyTimeoutChangeLeavesOldDeadline) {
    // Hold the actual writer lock. Kernel loopback buffering varies by platform.
    namespace net = LSX_LIB::DataTransfer::detail;
    auto session = std::make_shared<net::SocketSession>();
    int saved = 0;
    LSX_EXPECT_TRUE(net::configureTcpSend(session, 2000, saved));
    {
        std::lock_guard<std::timed_mutex> busy(session->writing);
        auto change = std::async(std::launch::async, [&] {
            return net::configureTcpSend(session, 40, saved);
        });
        LSX_EXPECT_TRUE(!change.get());
        LSX_EXPECT_EQ(saved, 2000);
        LSX_EXPECT_EQ(session->sendTimeoutMs, 2000);
    }
    LSX_EXPECT_TRUE(net::configureTcpSend(session, 40, saved));
    LSX_EXPECT_EQ(saved, 40);
    LSX_EXPECT_EQ(session->sendTimeoutMs, 40);
}
