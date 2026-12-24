/**
 * @file Bus.h
 * @brief LIBLSX 工具库 - 嵌入式总线封装（I2C / SPI，Linux 用户态）
 * @details 提供 LSX_LIB::Bus 命名空间下基于 Linux /dev 字符设备的总线封装：
 *  - I2cBus：/dev/i2c-N，基于 I2C_RDWR ioctl 的寄存器读写（8/16 位寄存器地址）
 *  - SpiBus：/dev/spidevX.Y，基于 SPI_IOC_MESSAGE 的全双工传输与模式配置
 *
 * 面向嵌入式 Linux，特性：
 *  - RAII 管理 fd，析构自动关闭
 *  - 打开、配置和收发返回 Result；系统调用出错时包含 errno
 *  - **可注入 fd**：构造时可传入已打开的 fd（测试用），也可 open() 打开设备，
 *    使 CI 无需真实硬件即可用 socketpair/pipe 验证逻辑。对端不再接收时写失败返回 Err，
 *    不更改进程的 SIGPIPE 处理器。借用 fd 须保持有效直到操作和 close 全部结束。
 *  - 线程安全（每次 ioctl 加互斥锁）
 *
 * @author 连思鑫（jinbilianshao）
 * @date 2026-11-11
 * @version 1.0
 *
 * ### 使用示例
 * @code
 * #include "Bus/Bus.h"
 *
 * void example() {
 *     LSX_LIB::Bus::I2cBus i2c("/dev/i2c-1", 0x48);
 *     if (auto r = i2c.open(); r.isErr()) return; // 实际应用请记录 r.error()
 *     auto temp = i2c.readRegister8(0x00);
 *     if (temp.isErr()) return;
 *
 *     LSX_LIB::Bus::SpiBus spi("/dev/spidev0.0");
 *     if (spi.open().isErr() || spi.setMode(0).isErr() ||
 *         spi.setSpeedHz(1000000).isErr()) return;
 *     auto rx = spi.transfer({0x01, 0x02});
 *     if (rx.isErr()) return;
 * }
 * @endcode
 */
#pragma once

#include <utility>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

#include "Result/Result.h"

namespace LSX_LIB {
namespace Bus {

using OpResult = Result::Result<void, std::string>;

/**
 * @class I2cBus
 * @brief Linux I2C 从设备封装（/dev/i2c-N）
 *
 * 采用 I2C_RDWR 复合消息实现"写寄存器地址 + 读/写数据"的标准时序，
 * 支持 8 位与 16 位寄存器地址（默认大端，LE 后缀表示小端地址）。
 */
class I2cBus
{
public:
    /// @param device 设备路径，如 "/dev/i2c-1"
    /// @param slave_addr 7 位从机地址（0x03~0x77）
    explicit I2cBus(std::string device, std::uint8_t slave_addr)
        : device_(std::move(device)), slave_addr_(slave_addr) {}

    /// 测试用构造：注入已打开的 fd（不拥有所有权时传 own=false）
    explicit I2cBus(int fd, std::uint8_t slave_addr, bool own = false)
        : slave_addr_(slave_addr), fd_(fd), own_fd_(own), injected_(true) {}

    ~I2cBus() { close(); }

    I2cBus(const I2cBus&) = delete;
    I2cBus& operator=(const I2cBus&) = delete;

    /// 打开设备。注入 fd 不可重开，close 后请重新构造。
    OpResult open();
    /// 等待在途操作结束，不中断阻塞 I/O。模拟端须设超时或可控地结束应答。
    void close();
    bool isOpen() const { std::lock_guard<std::mutex> lock(mtx_); return fd_ >= 0 && validAddress(); }

    /// 写 8 位寄存器地址 + 1 字节数据
    OpResult writeRegister8(std::uint8_t reg, std::uint8_t value);
    /// 读 8 位寄存器地址 → 1 字节
    Result::Result<std::uint8_t> readRegister8(std::uint8_t reg);

    /// 16 位寄存器地址（大端）
    OpResult writeRegister16(std::uint16_t reg, std::uint8_t value);
    Result::Result<std::uint8_t> readRegister16(std::uint16_t reg);

    /// 16 位寄存器地址（小端）；读仍以一次 I2C_RDWR 提交写地址和读数据。
    OpResult writeRegister16LE(std::uint16_t reg, std::uint8_t value);
    Result::Result<std::uint8_t> readRegister16LE(std::uint16_t reg);

    /// 连续读（8 位寄存器地址起，读 len 字节）
    Result::Result<std::vector<std::uint8_t>> readBlock(std::uint8_t reg, std::size_t len);
    /// 连续写（8 位寄存器地址起）
    OpResult writeBlock(std::uint8_t reg, const std::vector<std::uint8_t>& data);

    /// 裸写（无寄存器地址，直接发数据）
    OpResult writeRaw(const std::vector<std::uint8_t>& data);
    /// 裸读
    Result::Result<std::vector<std::uint8_t>> readRaw(std::size_t len);

    /// 探测从机是否存在（发送 0 字节写）
    bool probe();
    /// 探测从机是否存在（1 字节读回退，适用于不支持 Quick Write 的适配器/器件）
    Result::Result<bool> probeRead();

    /// 动态切换 7 位从机地址（0x03~0x77），适用于同总线多器件复用。
    OpResult setSlaveAddress(std::uint8_t addr);
    /// 按指定从机地址读 8 位寄存器（仅本次有效，不改变默认地址）。
    Result::Result<std::uint8_t> readRegister8At(std::uint8_t addr, std::uint8_t reg);
    /// 按指定从机地址写 8 位寄存器（仅本次有效，不改变默认地址）。
    OpResult writeRegister8At(std::uint8_t addr, std::uint8_t reg, std::uint8_t value);

    std::uint8_t slaveAddress() const { std::lock_guard<std::mutex> lock(mtx_); return slave_addr_; }

private:
    static bool isValidAddress(std::uint8_t addr) noexcept { return addr >= 0x03 && addr <= 0x77; }
    bool validAddress() const noexcept { return isValidAddress(slave_addr_); }
    /// 仅所有消息完成才算成功，不自动重试。
    OpResult transactLocked(std::uint8_t addr, std::vector<std::uint8_t>& write_buf,
                            std::vector<std::uint8_t>& read_buf, bool has_read);
    OpResult transactLocked(std::vector<std::uint8_t>& write_buf,
                            std::vector<std::uint8_t>& read_buf, bool has_read);

    std::string device_;
    std::uint8_t slave_addr_ = 0;
    int fd_ = -1;   // 声明顺序与上面构造函数的初始化列表一致
    bool own_fd_ = true;
    bool injected_ = false;
    mutable std::mutex mtx_;
};

/**
 * @class SpiBus
 * @brief Linux SPI 设备封装（/dev/spidevX.Y）
 */
class SpiBus
{
public:
    explicit SpiBus(std::string device)
        : device_(std::move(device)) {}

    /// 测试用构造：注入已打开的 fd
    explicit SpiBus(int fd, bool own = false)
        : fd_(fd), own_fd_(own), injected_(true) {}

    ~SpiBus() { close(); }

    SpiBus(const SpiBus&) = delete;
    SpiBus& operator=(const SpiBus&) = delete;

    OpResult open();
    /// 等待在途操作结束，不中断阻塞 I/O。模拟端须设超时或可控地结束应答。
    void close();
    bool isOpen() const { std::lock_guard<std::mutex> lock(mtx_); return fd_ >= 0; }

    /// SPI 模式（0~3，对应 CPOL/CPHA 组合）
    OpResult setMode(std::uint8_t mode);
    /// 每字节位数（通常 8）
    OpResult setBitsPerWord(std::uint8_t bits);
    /// 时钟频率（Hz）
    OpResult setSpeedHz(std::uint32_t hz);
    /// 位序：0=MSB first，1=LSB first
    OpResult setLsbFirst(bool lsb);

    /// 获取以上配置的当前值（-1 表示读取失败）
    int mode() const;
    int bitsPerWord() const;
    /// 兼容接口：失败返回 -1，超过 INT_MAX 时饱和为 INT_MAX。
    int speedHz() const;
    /// 获取完整的 32 位速率配置（Hz），不是实测时钟。
    Result::Result<std::uint32_t> speedHzExact() const;

    /// 多段 SPI 事务描述（一次 SPI_IOC_MESSAGE(N) 原子提交）
    struct SpiSegment
    {
        const std::uint8_t* tx = nullptr;
        std::uint8_t* rx = nullptr;
        std::size_t len = 0;
        std::uint32_t speed_hz = 0;
        std::uint16_t delay_usecs = 0;
        bool cs_change = false;
    };

    /// 全双工传输：发送 tx，返回等长的接收数据（tx 不可为空；speed_hz 为 0 时跟随设备默认值）
    Result::Result<std::vector<std::uint8_t>> transfer(
        const std::vector<std::uint8_t>& tx, std::uint32_t speed_hz = 0);

    /// 多段原子事务：按顺序执行 segments 中全部段（SPI_IOC_MESSAGE(N)）。
    OpResult transferBatch(const std::vector<SpiSegment>& segments);

    /// 半双工写（只提交发送缓冲区）
    OpResult write(const std::vector<std::uint8_t>& tx);
    /// 半双工读（真实设备由驱动发零，返回 1~4096 字节；更大请用 readLarge）
    Result::Result<std::vector<std::uint8_t>> read(std::size_t len);
    /// 大块半双工读（上限 1 MiB）
    Result::Result<std::vector<std::uint8_t>> readLarge(std::size_t len);

private:
    OpResult transferLocked(const std::uint8_t* tx, std::uint8_t* rx,
                            std::size_t size, std::uint32_t speed_hz);
    std::string device_;
    int fd_ = -1;
    bool own_fd_ = true;
    bool injected_ = false;
    std::uint32_t speed_hz_ = 1000000;
    std::uint8_t bits_ = 8;
    std::uint8_t mode_ = 0;
    mutable std::mutex mtx_;   // const getter 需要加锁
};

} // namespace Bus
} // namespace LSX_LIB
