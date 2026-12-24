/**
 * @file test_bus.cpp
 * @brief Bus 模块深度测试：I2C/SPI 注入 fd 路径（CI 无真实硬件）
 * @details 通过 socketpair 注入 fd 模拟设备读写，验证上层逻辑、Result 语义、
 *          参数校验与边界；真实设备 ioctl 及电气时序须另做板卡验收。
 */
#include "../tests/test_framework.h"

#include <atomic>
#include <chrono>
#include <cstring>
#include <future>
#include <thread>
#include <utility>
#include <vector>

#include <pthread.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include "Bus/Bus.h"
#include "../src/Bus/Transaction.h"

using namespace LSX_LIB::Bus;

namespace
{
using Bytes = std::vector<std::uint8_t>;

/// 创建一个 socketpair，返回两端 fd；可选启动回显线程
struct FdPair
{
    int a = -1, b = -1;
    std::thread echo;
    std::atomic<bool> stop{false};

    explicit FdPair(bool with_echo = true)
    {
        int fds[2];
        LSX_EXPECT_EQ(::socketpair(AF_UNIX, SOCK_STREAM, 0, fds), 0);
        a = fds[0]; b = fds[1];
        const timeval timeout{2, 0};
        if (::setsockopt(a, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) ||
            ::setsockopt(b, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) ||
            ::setsockopt(a, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout)) ||
            ::setsockopt(b, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout)))
        {
            ::close(a);
            ::close(b);
            throw std::runtime_error("cannot set mock bus timeout");
        }
        if (with_echo)
        {
            echo = std::thread([this]() {
                char buf[256];
                while (!stop.load())
                {
                    ssize_t n = ::recv(b, buf, sizeof(buf), MSG_DONTWAIT);
                    if (n > 0)
                    {
                        ::send(b, buf, static_cast<std::size_t>(n), MSG_NOSIGNAL);  // 原样回显
                    }
                    else if (n == 0) break;
                    else std::this_thread::sleep_for(std::chrono::milliseconds(1));
                }
            });
        }
    }
    void reply(const Bytes& data) const
    {
        LSX_EXPECT_EQ(::send(b, data.data(), data.size(), MSG_NOSIGNAL),
                      static_cast<ssize_t>(data.size()));
    }

    void expectRequest(const Bytes& expected) const
    {
        Bytes request(expected.size());
        LSX_EXPECT_EQ(::recv(b, request.data(), request.size(), MSG_WAITALL),
                      static_cast<ssize_t>(expected.size()));
        LSX_EXPECT_EQ(request, expected);
    }

    ~FdPair()
    {
        stop = true;
        if (echo.joinable()) echo.join();
        if (a >= 0) ::close(a);
        if (b >= 0) ::close(b);
    }
};
}

// ---------- I2cBus ----------

LSX_TEST(I2cBus, OpenInjectAndClose) {
    FdPair p(false);
    LSX_EXPECT_TRUE(p.a >= 0);
    I2cBus bus(p.a, 0x48, false);   // 不拥有 fd
    LSX_EXPECT_TRUE(bus.open().isOk());
    LSX_EXPECT_TRUE(bus.isOpen());
    LSX_EXPECT_EQ(bus.slaveAddress(), std::uint8_t(0x48));
    bus.close();
    LSX_EXPECT_TRUE(!bus.isOpen());
    LSX_EXPECT_TRUE(!bus.probe());
    p.reply({0xFE}); // 非拥有模式下，关闭对象不关闭原 fd。
    std::uint8_t value{};
    LSX_EXPECT_EQ(::recv(p.a, &value, 1, 0), 1);
    LSX_EXPECT_EQ(value, 0xFE);
}

LSX_TEST(I2cBus, OwnedDescriptorClosedAtDestruction) {
    FdPair p(false);
    {
        I2cBus owned(std::exchange(p.a, -1), 0x48, true);
        LSX_EXPECT_TRUE(owned.open().isOk() && owned.isOpen());
    }
    char byte;
    LSX_EXPECT_EQ(::recv(p.b, &byte, 1, MSG_DONTWAIT), 0); // 对端 EOF
}

LSX_TEST(I2cBus, OperationsWithoutOpenFail) {
    I2cBus bus("/dev/definitely_no_such_i2c", 0x48);
    LSX_EXPECT_TRUE(bus.writeRegister8(0, 1).isErr());
    LSX_EXPECT_TRUE(bus.readRegister8(0).isErr());
    LSX_EXPECT_TRUE(bus.readBlock(0, 4).isErr());
}

LSX_TEST(I2cBus, WriteRegister8InjectPath) {
    FdPair p(false);
    I2cBus bus(p.a, 0x50, false);
    LSX_EXPECT_TRUE(bus.open().isOk());
    // 注入路径：写 [reg, value] 到 fd
    LSX_EXPECT_TRUE(bus.writeRegister8(0x12, 0xAB).isOk());
    p.expectRequest({0x12, 0xAB});
}

LSX_TEST(I2cBus, ReadRegister8InjectPathEcho) {
    FdPair p(true);   // 回显：写出去的 [reg] 会被读回来当作数据
    I2cBus bus(p.a, 0x50, false);
    LSX_EXPECT_TRUE(bus.open().isOk());
    auto r = bus.readRegister8(0x34);
    LSX_EXPECT_TRUE(r.isOk());
    LSX_EXPECT_EQ(r.value(), std::uint8_t(0x34));   // 回显把寄存器地址送回
}

LSX_TEST(I2cBus, WriteRegister16InjectPath) {
    FdPair p(false);
    I2cBus bus(p.a, 0x50, false);
    LSX_EXPECT_TRUE(bus.open().isOk());
    LSX_EXPECT_TRUE(bus.writeRegister16(0x1234, 0xCD).isOk());
    p.expectRequest({0x12, 0x34, 0xCD});
}

LSX_TEST(I2cBus, ReadRegister16AndBlockWireOrder) {
    FdPair p(false);
    I2cBus bus(p.a, 0x50);
    LSX_EXPECT_TRUE(bus.open().isOk());
    p.reply({0xCD});
    const auto reg = bus.readRegister16(0xAB12);
    LSX_EXPECT_TRUE(reg.isOk() && reg.value() == 0xCD);
    p.expectRequest({0xAB, 0x12});
    const Bytes data{0x00, 0xFF, 0x20};
    LSX_EXPECT_TRUE(bus.writeBlock(0xF0, data).isOk());
    p.expectRequest({0xF0, 0x00, 0xFF, 0x20});
    p.reply(data);
    const auto block = bus.readBlock(0xF0, data.size());
    LSX_EXPECT_TRUE(block.isOk() && block.value() == data);
    p.expectRequest({0xF0});
}

LSX_TEST(I2cBus, LittleEndianRegisterAddress) {
    FdPair p(false);
    I2cBus bus(p.a, 0x50);
    LSX_EXPECT_TRUE(bus.writeRegister16LE(0x1234, 0xCD).isOk());
    p.expectRequest({0x34, 0x12, 0xCD});
    p.reply({0x5A});
    const auto result = bus.readRegister16LE(0x1234);
    LSX_EXPECT_TRUE(result.isOk() && result.value() == 0x5A);
    p.expectRequest({0x34, 0x12});
    bus.close();
    LSX_EXPECT_TRUE(bus.readRegister16LE(1).isErr() && bus.writeRegister16LE(1, 2).isErr());
}

LSX_TEST(I2cBus, CloseWaitsForOutstandingReply) {
    FdPair p(false);
    I2cBus bus(p.a, 0x50);
    auto read = std::async(std::launch::async, [&] { return bus.readRegister8(0x22); });
    p.expectRequest({0x22}); // request issued; reading with bounded timeout while holding the lock
    auto close = std::async(std::launch::async, [&] { bus.close(); });
    LSX_EXPECT_TRUE(close.wait_for(std::chrono::milliseconds(20)) == std::future_status::timeout);
    p.reply({0xAB});
    const auto result = read.get();
    close.get();
    LSX_EXPECT_TRUE(result.isOk() && result.value() == 0xAB && !bus.isOpen());
}

LSX_TEST(I2cBus, BlockLengthValidation) {
    FdPair p(true);
    I2cBus bus(p.a, 0x50, false);
    LSX_EXPECT_TRUE(bus.open().isOk());
    LSX_EXPECT_TRUE(bus.readBlock(0, 0).isErr());        // 0 长度非法
    LSX_EXPECT_TRUE(bus.readBlock(0, 9000).isErr());     // 超上限
    LSX_EXPECT_TRUE(bus.writeBlock(0, {}).isErr());      // 空写非法
    LSX_EXPECT_TRUE(bus.writeBlock(0, Bytes(8192)).isErr()); // 还需一字节寄存器地址
    LSX_EXPECT_TRUE(bus.writeRaw({}).isErr() && bus.writeRaw(Bytes(65536)).isErr());
    LSX_EXPECT_TRUE(bus.readRaw(0).isErr() && bus.readRaw(8193).isErr());
}

LSX_TEST(I2cBus, RawReadWriteInjectEcho) {
    FdPair p(true);
    I2cBus bus(p.a, 0x50, false);
    LSX_EXPECT_TRUE(bus.open().isOk());
    const Bytes sent{1, 2, 3};
    LSX_EXPECT_TRUE(bus.writeRaw(sent).isOk());
    const auto r = bus.readRaw(sent.size());
    LSX_EXPECT_TRUE(r.isOk() && r.value() == sent);
}

LSX_TEST(I2cBus, ShortReplyIsNotSuccessful) {
    FdPair p(false);
    I2cBus bus(p.a, 0x50);
    p.reply({0x01});
    LSX_EXPECT_EQ(::shutdown(p.b, SHUT_WR), 0);
    const auto r = bus.readBlock(0x20, 2);
    LSX_EXPECT_TRUE(r.isErr() && r.error().find("EOF") != std::string::npos &&
                    r.error().find("expected=2, actual=1") != std::string::npos);
    p.expectRequest({0x20});
}

LSX_TEST(I2cBus, ProbeOnInjectedFd) {
    FdPair p(false);
    I2cBus bus(p.a, 0x50, false);
    LSX_EXPECT_TRUE(bus.open().isOk());
    LSX_EXPECT_TRUE(bus.probe());   // 注入路径恒 true
}

LSX_TEST(I2cBus, InvalidSlaveAddressRejectedOnRealOpen) {
    I2cBus bus("/dev/null", 0x00);
    LSX_EXPECT_TRUE(bus.open().isErr());   // 地址 0 非法，先于 open 失败
}

// ---------- SpiBus ----------

LSX_TEST(SpiBus, OpenInjectAndClose) {
    FdPair p(false);
    SpiBus bus(p.a, false);
    LSX_EXPECT_TRUE(bus.open().isOk());
    LSX_EXPECT_TRUE(bus.isOpen());
    bus.close();
    LSX_EXPECT_TRUE(!bus.isOpen());
    LSX_EXPECT_TRUE(bus.read(1).isErr() && bus.write({0}).isErr());
    SpiBus owned(std::exchange(p.a, -1), true);
    LSX_EXPECT_TRUE(owned.open().isOk());
    owned.close();
    owned.close();
    char byte;
    LSX_EXPECT_EQ(::recv(p.b, &byte, 1, MSG_DONTWAIT), 0);
}

LSX_TEST(SpiBus, ConfigInjectPath) {
    FdPair p(false);
    SpiBus bus(p.a, false);
    LSX_EXPECT_TRUE(bus.open().isOk());
    LSX_EXPECT_TRUE(bus.setMode(0).isOk());
    LSX_EXPECT_TRUE(bus.setMode(3).isOk());
    LSX_EXPECT_TRUE(bus.setMode(4).isErr());          // 非法模式
    LSX_EXPECT_TRUE(bus.setBitsPerWord(8).isOk());
    LSX_EXPECT_TRUE(bus.setBitsPerWord(0).isErr());
    LSX_EXPECT_TRUE(bus.setSpeedHz(1000000).isOk());
    LSX_EXPECT_TRUE(bus.setSpeedHz(0).isErr());
    LSX_EXPECT_TRUE(bus.setLsbFirst(true).isOk());
    LSX_EXPECT_EQ(bus.mode(), 3);
    LSX_EXPECT_EQ(bus.bitsPerWord(), 8);
    LSX_EXPECT_EQ(bus.speedHz(), 1000000);
}

LSX_TEST(SpiBus, ClosedSocketAndPipeReportErrors) {
    struct sigaction before{}, after{};
    sigset_t original, current;
    LSX_EXPECT_EQ(::sigaction(SIGPIPE, nullptr, &before), 0);
    LSX_EXPECT_EQ(::pthread_sigmask(SIG_BLOCK, nullptr, &original), 0);
    FdPair pair(false);
    LSX_EXPECT_EQ(::shutdown(pair.b, SHUT_RD), 0);
    const auto socketResult = I2cBus(pair.a, 0x50).readRegister8(0x12);
    const auto code = "errno=" + std::to_string(EPIPE) + ")";
    LSX_EXPECT_TRUE(socketResult.isErr() && socketResult.error().find(code) != std::string::npos);

    int fds[2];
    LSX_EXPECT_EQ(::pipe(fds), 0);
    SpiBus writer(fds[1], true);
    const auto first = writer.write({0xCD});
    std::uint8_t byte{};
    const auto n = first.isOk() ? ::read(fds[0], &byte, 1) : -1;
    ::close(fds[0]);
    LSX_EXPECT_TRUE(first.isOk() && n == 1 && byte == 0xCD);
    const auto pipeResult = writer.transfer({1, 2});
    LSX_EXPECT_TRUE(pipeResult.isErr() && pipeResult.error().find(code) != std::string::npos);
    LSX_EXPECT_EQ(::sigaction(SIGPIPE, nullptr, &after), 0);
    LSX_EXPECT_EQ(::pthread_sigmask(SIG_BLOCK, nullptr, &current), 0);
    LSX_EXPECT_TRUE(before.sa_handler == after.sa_handler);
    LSX_EXPECT_EQ(::sigismember(&original, SIGPIPE), ::sigismember(&current, SIGPIPE));
}

LSX_TEST(SpiBus, ExactSpeedAndLegacySaturation) {
    FdPair p(false);
    SpiBus bus(p.a);
    const auto limit = static_cast<std::uint32_t>(std::numeric_limits<int>::max());
    for (const std::uint32_t hz : {1u, limit, limit + 1u, UINT32_MAX}) {
        LSX_EXPECT_TRUE(bus.setSpeedHz(hz).isOk());
        const auto exact = bus.speedHzExact();
        LSX_EXPECT_TRUE(exact.isOk() && exact.value() == hz);
        LSX_EXPECT_EQ(bus.speedHz(), static_cast<int>(std::min(hz, limit)));
    }
    bus.close();
    LSX_EXPECT_TRUE(bus.speedHzExact().isErr() && bus.speedHz() == -1);
}

LSX_TEST(SpiBus, TransferInjectEcho) {
    FdPair p(true);
    SpiBus bus(p.a, false);
    LSX_EXPECT_TRUE(bus.open().isOk());
    LSX_EXPECT_TRUE(bus.setSpeedHz(800000).isOk());
    auto r = bus.transfer({0x01, 0x02, 0x03, 0x04}, 400000);
    LSX_EXPECT_EQ(bus.speedHz(), 800000); // 单次速率参数不改默认值，真实时钟需板卡验证。
    LSX_EXPECT_TRUE(r.isOk());
    std::vector<std::uint8_t> expect = {0x01, 0x02, 0x03, 0x04};
    LSX_EXPECT_TRUE(r.value() == expect);   // 回显 = 全双工等长
}

LSX_TEST(SpiBus, TransferEmptyRejected) {
    FdPair p(true);
    SpiBus bus(p.a, false);
    LSX_EXPECT_TRUE(bus.open().isOk());
    LSX_EXPECT_TRUE(bus.transfer({}).isErr());
}

LSX_TEST(SpiBus, WriteAndReadAreUnidirectional) {
    FdPair p(false);
    SpiBus bus(p.a);
    LSX_EXPECT_TRUE(bus.open().isOk());
    LSX_EXPECT_TRUE(bus.write({0xAA, 0xBB}).isOk());
    p.expectRequest({0xAA, 0xBB});
    p.reply({0x03, 0x04});
    const auto r = bus.read(2);
    LSX_EXPECT_TRUE(r.isOk() && r.value() == Bytes({3, 4}));
    char unexpected;
    LSX_EXPECT_TRUE(::recv(p.b, &unexpected, 1, MSG_DONTWAIT) == -1 &&
                    (errno == EAGAIN || errno == EWOULDBLOCK));
}

LSX_TEST(SpiBus, ShortReplyIsNotSuccessful) {
    FdPair p(false);
    SpiBus bus(p.a);
    p.reply({0x00});
    LSX_EXPECT_EQ(::shutdown(p.b, SHUT_WR), 0);
    const auto r = bus.transfer({0x10, 0x20});
    LSX_EXPECT_TRUE(r.isErr() && r.error().find("EOF") != std::string::npos &&
                    r.error().find("expected=2, actual=1") != std::string::npos);
    p.expectRequest({0x10, 0x20});
}

LSX_TEST(SpiBus, ReadLengthValidation) {
    FdPair p(true);
    SpiBus bus(p.a, false);
    LSX_EXPECT_TRUE(bus.open().isOk());
    LSX_EXPECT_TRUE(bus.read(0).isErr());
    LSX_EXPECT_TRUE(bus.read(5000).isErr());
}

LSX_TEST(SpiBus, OperationsWithoutOpenFail) {
    SpiBus bus("/dev/definitely_no_such_spi");
    LSX_EXPECT_TRUE(bus.setMode(0).isErr());
    LSX_EXPECT_TRUE(bus.transfer({1}).isErr());
    LSX_EXPECT_EQ(bus.mode(), -1);
}

LSX_TEST(SpiBus, ConcurrentTransfersSerialized) {
    FdPair p(true);
    SpiBus bus(p.a, false);
    LSX_EXPECT_TRUE(bus.open().isOk());
    std::atomic<int> ok{0};
    std::vector<std::thread> ts;
    for (int t = 0; t < 4; ++t)
    {
        ts.emplace_back([&bus, &ok, t]() {
            for (int i = 0; i < 20; ++i) {
                const Bytes tx{static_cast<std::uint8_t>(t), static_cast<std::uint8_t>(i)};
                const auto rx = bus.transfer(tx);
                if (rx.isOk() && rx.value() == tx) ++ok;
            }
        });
    }
    for (auto& t : ts) t.join();
    LSX_EXPECT_EQ(ok.load(), 80);   // 互斥保护下全部成功
}

LSX_TEST(I2cBus, DriverMustCompleteEveryMessage) {
    for (int count : {1, 2}) {
        for (int actual = -1; actual <= count; ++actual) {
            errno = EIO;
            const auto status = detail::checkCount("I2C_RDWR", count, actual);
            LSX_EXPECT_EQ(status.isOk(), actual == count);
            if (actual < 0)
                LSX_EXPECT_TRUE(status.error().find("errno=" + std::to_string(EIO)) != std::string::npos);
            else if (actual != count)
                LSX_EXPECT_TRUE(status.error().find("actual=" + std::to_string(actual)) != std::string::npos);
        }
    }
    FdPair p(false);
    I2cBus bus(p.a, 0x50);
    p.reply({0});
    auto r = bus.readRegister8(0x20);
    LSX_EXPECT_TRUE(r.isOk() && r.value() == 0);
}

LSX_TEST(I2cBus, BothBackendsEnforceAddressRange) {
    FdPair p(false);
    for (std::uint8_t addr : {0, 1, 2, 3, 0x77, 0x78, 0x7F, 0x80}) {
        I2cBus injected(p.a, addr);
        I2cBus path("/dev/null", addr); // open only, no device transactions
        const bool valid = addr >= 3 && addr <= 0x77;
        LSX_EXPECT_EQ(injected.open().isOk(), valid);
        LSX_EXPECT_EQ(injected.isOpen(), valid);
        LSX_EXPECT_EQ(injected.probe(), valid);
        LSX_EXPECT_EQ(path.open().isOk(), valid);
        if (!valid) LSX_EXPECT_TRUE(injected.writeRaw({1}).isErr());
    }
}

LSX_TEST(SpiBus, DescriptorFlagsLengthDirectionAndSpeed) {
    const auto max = static_cast<std::size_t>(std::numeric_limits<int>::max());
    LSX_EXPECT_TRUE(detail::validSpiLength(max) && !detail::validSpiLength(max + 1));
    LSX_EXPECT_TRUE(!detail::validSpiLength(0));
    const std::uint32_t flags = SPI_LSB_FIRST | SPI_CS_HIGH | 0x100u;
    LSX_EXPECT_EQ(detail::withMode(flags | 3u, 2), flags | 2u);
    std::uint8_t tx[2]{}, rx[2]{};
    const auto w = detail::spiMessage(tx, nullptr, 2, 0);
    const auto r = detail::spiMessage(nullptr, rx, 2, 0);
    const auto x = detail::spiMessage(tx, rx, 2, 400000);
    LSX_EXPECT_TRUE(w.tx_buf && !w.rx_buf && !r.tx_buf && r.rx_buf);
    LSX_EXPECT_TRUE(x.tx_buf && x.rx_buf && x.speed_hz == 400000 && !x.bits_per_word);
    LSX_EXPECT_TRUE(!w.speed_hz && !w.bits_per_word && !r.speed_hz && !r.bits_per_word);
    LSX_EXPECT_TRUE(w.len == 2 && r.len == 2 && x.len == 2);
    LSX_EXPECT_TRUE(detail::checkCount("SPI", 2, 1).isErr());
}

LSX_TEST(SpiBus, ClosedDescriptorsCannotReopenOrQuery) {
    FdPair p(false);
    LSX_EXPECT_TRUE(I2cBus(-1, 0x50).open().isErr() && SpiBus(-1).open().isErr());
    SpiBus invalid(std::numeric_limits<int>::max());
    LSX_EXPECT_TRUE(invalid.open().isErr() && !invalid.isOpen());
    for (bool own : {false, true}) {
        SpiBus spi(own ? ::dup(p.a) : p.a, own);
        I2cBus i2c(own ? ::dup(p.a) : p.a, 0x50, own);
        LSX_EXPECT_TRUE(spi.open().isOk() && i2c.open().isOk());
        LSX_EXPECT_TRUE(spi.setSpeedHz(UINT32_MAX).isOk());
        LSX_EXPECT_EQ(spi.speedHz(), std::numeric_limits<int>::max());
        LSX_EXPECT_TRUE(spi.setLsbFirst(true).isOk() && spi.setMode(2).isOk());
        LSX_EXPECT_EQ(spi.mode(), 2);
        spi.close();
        i2c.close();
        LSX_EXPECT_TRUE(spi.open().isErr() && i2c.open().isErr());
        LSX_EXPECT_TRUE(spi.mode() == -1 && spi.speedHz() == -1 && spi.bitsPerWord() == -1);
    }
}

LSX_TEST(Bus, Phase2PathsMultiAddrAndSpiBatch) {
    // Reject empty and embedded-NUL device paths
    I2cBus emptyI2c("", 0x48);
    I2cBus nulI2c(std::string("/dev/i2c-0\0x", 12), 0x48);
    SpiBus emptySpi("");
    SpiBus nulSpi(std::string("/dev/spidev0.0\0x", 16));
    LSX_EXPECT_TRUE(emptyI2c.open().isErr() && nulI2c.open().isErr());
    LSX_EXPECT_TRUE(emptySpi.open().isErr() && nulSpi.open().isErr());

    // Multi-address I2C & probeRead over socketpair
    int sv[2]{-1, -1};
    LSX_EXPECT_EQ(::socketpair(AF_UNIX, SOCK_STREAM, 0, sv), 0);
    I2cBus i2c(sv[0], 0x48, true);
    auto peer = std::async(std::launch::async, [fd = sv[1]] {
        std::uint8_t buf[4]{};
        const ssize_t n = ::read(fd, buf, 1); // readRegister8At(0x52, 0x0A)
        const std::uint8_t r = (n == 1 && buf[0] == 0x0A) ? 0x55 : 0x00;
        (void)::write(fd, &r, 1);
        const std::uint8_t p = 0xAA; // probeRead
        (void)::write(fd, &p, 1);
        ::close(fd);
    });
    LSX_EXPECT_TRUE(i2c.setSlaveAddress(0x52).isOk());
    LSX_EXPECT_EQ(i2c.slaveAddress(), 0x52);
    LSX_EXPECT_TRUE(i2c.setSlaveAddress(0x01).isErr());
    auto reg = i2c.readRegister8At(0x52, 0x0A);
    LSX_EXPECT_TRUE(reg.isOk() && reg.value() == 0x55);
    auto pr = i2c.probeRead();
    LSX_EXPECT_TRUE(pr.isOk() && pr.value());
    peer.get();

    // SPI transferBatch & readLarge over socketpair
    int sv2[2]{-1, -1};
    LSX_EXPECT_EQ(::socketpair(AF_UNIX, SOCK_STREAM, 0, sv2), 0);
    SpiBus spi(sv2[0], true);
    std::vector<std::uint8_t> tx = {0x01, 0x02};
    std::vector<std::uint8_t> rx(2);
    auto speer = std::async(std::launch::async, [fd = sv2[1]] {
        std::uint8_t tmp[4]{};
        (void)::read(fd, tmp, 2);
        const std::uint8_t reply[2]{0xA1, 0xB2};
        (void)::write(fd, reply, 2);
        std::vector<std::uint8_t> big(5000, 0x5C);
        std::size_t sent = 0;
        while (sent < big.size()) {
            const ssize_t n = ::write(fd, big.data() + sent, big.size() - sent);
            if (n <= 0) break;
            sent += static_cast<std::size_t>(n);
        }
        ::close(fd);
    });
    std::vector<SpiBus::SpiSegment> segs = {
        {tx.data(), nullptr, tx.size(), 0, 0, false},
        {nullptr, rx.data(), rx.size(), 0, 0, true}
    };
    LSX_EXPECT_TRUE(spi.transferBatch(segs).isOk());
    LSX_EXPECT_EQ(rx[0], 0xA1);
    LSX_EXPECT_EQ(rx[1], 0xB2);
    auto big = spi.readLarge(5000);
    LSX_EXPECT_TRUE(big.isOk() && big.value().size() == 5000 && big.value()[4999] == 0x5C);
    speer.get();
}
