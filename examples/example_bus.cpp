// 用 Unix socketpair 模拟 I2C/SPI，不访问板卡设备。真实设备使用路径构造。
#include "example_check.h"
#include "Bus/Bus.h"

#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

namespace bus = LSX_LIB::Bus;
using Bytes = std::vector<std::uint8_t>;

struct SimulatedBus
{
    int fd[2];

    SimulatedBus()
    {
        example::check(::socketpair(AF_UNIX, SOCK_STREAM, 0, fd) == 0, "创建模拟总线");
    }

    ~SimulatedBus()
    {
        ::close(fd[0]);
        ::close(fd[1]);
    }

    void setTimeouts() const
    {
        const timeval timeout{2, 0};
        for (int socket : fd) {
            example::check(::setsockopt(socket, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) == 0,
                           "设置模拟设备的接收超时");
            example::check(::setsockopt(socket, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout)) == 0,
                           "设置模拟设备的发送超时");
        }
    }

    // 模拟设备预先提供该次事务的响应。
    void respond(const Bytes& bytes) const
    {
        example::check(::send(fd[1], bytes.data(), bytes.size(), MSG_NOSIGNAL) == static_cast<ssize_t>(bytes.size()),
                       "写入模拟设备响应");
    }

    // 检查库实际写给设备的字节。MSG_WAITALL 等待该事务的全部字节。
    void expectRequest(const Bytes& expected) const
    {
        Bytes bytes(expected.size());
        const auto received = ::recv(fd[1], bytes.data(), bytes.size(), MSG_WAITALL);
        example::check(received == static_cast<ssize_t>(bytes.size()) && bytes == expected,
                       "总线请求字节与预期一致");
    }
};

int main() try
{
    SimulatedBus mock;
    mock.setTimeouts();

    bus::I2cBus i2c(mock.fd[0], 0x48, false); // false 表示 fd 仍归模拟设备所有。
    example::check(i2c.open().isOk() && i2c.probe(), "打开并探测 I2C 从机");
    example::check(i2c.writeRegister8(0x10, 0xAB).isOk(), "写入 8 位地址的寄存器");
    mock.expectRequest({0x10, 0xAB});
    example::check(i2c.writeRegister16(0x1234, 0xEF).isOk(), "写入 16 位地址的寄存器");
    mock.expectRequest({0x12, 0x34, 0xEF});
    mock.respond({0xAB});
    const auto register8 = i2c.readRegister8(0x10);
    example::check(register8.isOk() && register8.value() == 0xAB, "读取 8 位地址的寄存器");
    mock.expectRequest({0x10});
    mock.respond({0xCD});
    const auto register16 = i2c.readRegister16(0x1234);
    example::check(register16.isOk() && register16.value() == 0xCD, "读取 16 位地址的寄存器");
    mock.expectRequest({0x12, 0x34});

    // 小端器件只改变地址的字节序，不要拆成 writeRaw 和 readRaw 两次调用。
    example::check(i2c.writeRegister16LE(0x1234, 0xEF).isOk(), "写入小端地址的寄存器");
    mock.expectRequest({0x34, 0x12, 0xEF});
    mock.respond({0xCD});
    const auto little = i2c.readRegister16LE(0x1234);
    example::check(little.isOk() && little.value() == 0xCD, "读取小端地址的寄存器");
    mock.expectRequest({0x34, 0x12});

    mock.respond({0x01, 0x02});
    const auto block = i2c.readBlock(0x20, 2);
    example::check(block.isOk() && block.value() == Bytes{0x01, 0x02}, "按寄存器地址读取 I2C 数据块");
    mock.expectRequest({0x20});
    example::check(i2c.writeBlock(0x20, {0x03, 0x04}).isOk(), "写入 I2C 数据块");
    mock.expectRequest({0x20, 0x03, 0x04});
    // 参数错误应在传输前返回，不能给下一笔事务留下额外字节。
    example::check(i2c.readBlock(0x20, 0).isErr() && i2c.writeBlock(0x20, {}).isErr(),
                   "拒绝空数据块");
    example::check(i2c.writeRaw({0x33}).isOk() && i2c.slaveAddress() == 0x48, "I2C 裸写及从机地址");
    mock.expectRequest({0x33});
    mock.respond({0x44});
    const auto raw = i2c.readRaw(1);
    example::check(raw.isOk() && raw.value() == Bytes{0x44}, "I2C 裸读");
    i2c.close();
    example::check(!i2c.isOpen() && !i2c.probe() && i2c.readRaw(1).isErr(), "关闭后拒绝 I2C 请求");

    bus::SpiBus spi(mock.fd[0], false);
    example::check(spi.open().isOk(), "打开 SPI");
    example::check(spi.setMode(3).isOk() && spi.setBitsPerWord(8).isOk() &&
                   spi.setSpeedHz(500000).isOk() && spi.setLsbFirst(false).isOk(),
                   "配置 SPI 模式、位宽、速率及位序");
    const auto speed = spi.speedHzExact();
    example::check(speed.isOk() && speed.value() == 500000, "读取完整 SPI 速率配置");
    example::check(spi.setMode(4).isErr() && spi.setSpeedHz(0).isErr() &&
                   spi.setBitsPerWord(0).isErr() && spi.mode() == 3 &&
                   spi.bitsPerWord() == 8 && spi.speedHz() == 500000,
                   "拒绝非法配置并保留原 SPI 参数");
    mock.respond({0x05, 0x06});
    const auto received = spi.transfer({0xA0, 0xA1});
    example::check(received.isOk() && received.value() == Bytes{0x05, 0x06}, "SPI 全双工传输");
    mock.expectRequest({0xA0, 0xA1});
    example::check(spi.write({0xA2}).isOk(), "SPI 单向写入，不等待响应");
    mock.expectRequest({0xA2});
    mock.respond({0x07});
    const auto readback = spi.read(1);
    example::check(readback.isOk() && readback.value() == Bytes{0x07}, "SPI 读取");
    // 单向读：真实设备由驱动提供时钟，模拟设备只需给出响应。
    spi.close();
    example::check(!spi.isOpen() && spi.transfer({0x01}).isErr(), "关闭后拒绝 SPI 请求");

    std::cout << "I2C 寄存器、数据块和 SPI 传输验证通过\n";
    return 0;
}
catch (const std::exception& error)
{
    return example::fail(error);
}
