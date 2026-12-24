/**
 * @file Bus.cpp
 * @brief I2C / SPI Linux 用户态实现
 */
#ifdef __linux__
#include "Bus/Bus.h"
#include "Transaction.h"

#include <cerrno>
#include <limits>
#include <cstring>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>

#include <linux/i2c-dev.h>
#include <linux/i2c.h>
#include <linux/spi/spidev.h>

namespace LSX_LIB {
namespace Bus {

using detail::errnoMsg;

namespace
{
OpResult checkInjectedFd(int& fd)
{
    if (fd < 0) return Result::Err(std::string("invalid or closed injected fd"));
    if (::fcntl(fd, F_GETFD) == -1) {
        const int e = errno;
        if (e == EBADF) fd = -1;
        return Result::Err(errnoMsg("invalid injected fd", e));
    }
    return {};
}

// Do not retry short writes: a partial request may already be visible to the peer.
OpResult injectedWrite(int fd, const std::uint8_t* tx, std::size_t size)
{
    const auto sent = ::send(fd, tx, size, MSG_NOSIGNAL);
    if (sent >= 0 || errno != ENOTSOCK)
        return detail::checkCount("injected write", size, sent);

    // Pipes do not support MSG_NOSIGNAL. Temporarily block SIGPIPE in this thread
    // only and leave any signal already pending on entry for the caller.
    sigset_t pipeSignal, pending;
    ::sigemptyset(&pipeSignal);
    ::sigaddset(&pipeSignal, SIGPIPE);
    sigset_t previous;
    const int error = ::pthread_sigmask(SIG_BLOCK, &pipeSignal, &previous);
    if (error) return Result::Err(errnoMsg("block SIGPIPE", error));
    struct RestoreMask {
        sigset_t mask;
        ~RestoreMask() { ::pthread_sigmask(SIG_SETMASK, &mask, nullptr); }
    } restore{previous};
    if (::sigpending(&pending) < 0) return Result::Err(errnoMsg("query pending signals"));
    const auto written = ::write(fd, tx, size);
    const int saved = errno;
    // Linux can signal even when a reader closes after a partial pipe write.
    if (!::sigismember(&pending, SIGPIPE) &&
        ((written < 0 && saved == EPIPE) || (written >= 0 && std::size_t(written) < size))) {
        const timespec nowait{};
        while (::sigtimedwait(&pipeSignal, nullptr, &nowait) < 0 && errno == EINTR) {}
    }
    errno = saved;
    return detail::checkCount("injected write", size, written);
}

OpResult injectedTransfer(int fd, const std::uint8_t* tx, std::size_t txSize,
                          std::uint8_t* rx, std::size_t rxSize)
{
    if (txSize) {
        auto result = injectedWrite(fd, tx, txSize);
        if (result.isErr()) return result;
    }
    std::size_t got = 0;
    while (got < rxSize) {
        const auto n = ::read(fd, rx + got, rxSize - got);
        if (n < 0) {
            if (errno == EINTR) continue;
            return Result::Err(errnoMsg("injected read failed"));
        }
        if (!n) return detail::checkCount("injected read EOF", rxSize, got);
        got += static_cast<std::size_t>(n);
    }
    return {};
}

// Reverse the address bytes before using the existing big-endian wire encoder.
constexpr std::uint16_t swapAddress(std::uint16_t reg)
{
    return static_cast<std::uint16_t>((reg >> 8) | (reg << 8));
}
} // namespace

// ==================== I2cBus ====================

OpResult I2cBus::open()
{
    std::lock_guard<std::mutex> lock(mtx_);
    if (!validAddress())
        return Result::Err(std::string("I2C address must be 0x03..0x77"));
    if (injected_) return checkInjectedFd(fd_);
    if (fd_ >= 0) return OpResult();
    if (device_.empty() || device_.find('\0') != std::string::npos)
        return Result::Err(std::string("invalid I2C device path"));
    int fd = ::open(device_.c_str(), O_RDWR | O_CLOEXEC);
    if (fd < 0) return Result::Err(errnoMsg("open i2c device failed"));
    fd_ = fd;
    own_fd_ = true;
    return OpResult();
}

void I2cBus::close()
{
    std::lock_guard<std::mutex> lk(mtx_);
    if (fd_ >= 0 && own_fd_) ::close(fd_);
    fd_ = -1;
}

OpResult I2cBus::transactLocked(std::uint8_t addr, std::vector<std::uint8_t>& write_buf,
                                 std::vector<std::uint8_t>& read_buf, bool has_read)
{
    if (!isValidAddress(addr)) return Result::Err(std::string("I2C address must be 0x03..0x77"));
    if (injected_)
        return injectedTransfer(fd_, write_buf.data(), write_buf.size(),
                                read_buf.data(), has_read ? read_buf.size() : 0);

    struct i2c_msg msgs[2];
    int n = 0;
    if (!write_buf.empty())
    {
        msgs[n].addr = addr;
        msgs[n].flags = 0;
        msgs[n].len = static_cast<std::uint16_t>(write_buf.size());
        msgs[n].buf = write_buf.data();
        ++n;
    }
    if (has_read)
    {
        msgs[n].addr = addr;
        msgs[n].flags = I2C_M_RD;
        msgs[n].len = static_cast<std::uint16_t>(read_buf.size());
        msgs[n].buf = read_buf.data();
        ++n;
    }
    if (n == 0) return {};
    struct i2c_rdwr_ioctl_data data{};
    data.msgs = msgs;
    data.nmsgs = static_cast<std::uint32_t>(n);
    return detail::checkCount("I2C_RDWR", n, ::ioctl(fd_, I2C_RDWR, &data));
}

OpResult I2cBus::transactLocked(std::vector<std::uint8_t>& write_buf,
                                 std::vector<std::uint8_t>& read_buf, bool has_read)
{
    return transactLocked(slave_addr_, write_buf, read_buf, has_read);
}

OpResult I2cBus::writeRegister8(std::uint8_t reg, std::uint8_t value)
{
    std::lock_guard<std::mutex> lk(mtx_);
    if (fd_ < 0) return Result::Err(std::string("I2C bus not open"));
    std::vector<std::uint8_t> w = {reg, value};
    std::vector<std::uint8_t> r;
    return transactLocked(w, r, false);
}

Result::Result<std::uint8_t> I2cBus::readRegister8(std::uint8_t reg)
{
    std::lock_guard<std::mutex> lk(mtx_);
    if (fd_ < 0) return Result::Err(std::string("I2C bus not open"));
    std::vector<std::uint8_t> w = {reg};
    std::vector<std::uint8_t> r(1);
    if (auto status = transactLocked(w, r, true); status.isErr()) return Result::Err(status.error());
    return Result::Ok(r[0]);
}

OpResult I2cBus::writeRegister16(std::uint16_t reg, std::uint8_t value)
{
    std::lock_guard<std::mutex> lk(mtx_);
    if (fd_ < 0) return Result::Err(std::string("I2C bus not open"));
    std::vector<std::uint8_t> w = {
        static_cast<std::uint8_t>(reg >> 8), static_cast<std::uint8_t>(reg & 0xFF), value};
    std::vector<std::uint8_t> r;
    return transactLocked(w, r, false);
}

Result::Result<std::uint8_t> I2cBus::readRegister16(std::uint16_t reg)
{
    std::lock_guard<std::mutex> lk(mtx_);
    if (fd_ < 0) return Result::Err(std::string("I2C bus not open"));
    std::vector<std::uint8_t> w = {
        static_cast<std::uint8_t>(reg >> 8), static_cast<std::uint8_t>(reg & 0xFF)};
    std::vector<std::uint8_t> r(1);
    if (auto status = transactLocked(w, r, true); status.isErr()) return Result::Err(status.error());
    return Result::Ok(r[0]);
}

OpResult I2cBus::writeRegister16LE(std::uint16_t reg, std::uint8_t value)
{
    return writeRegister16(swapAddress(reg), value);
}

Result::Result<std::uint8_t> I2cBus::readRegister16LE(std::uint16_t reg)
{
    return readRegister16(swapAddress(reg));
}

Result::Result<std::vector<std::uint8_t>> I2cBus::readBlock(std::uint8_t reg, std::size_t len)
{
    std::lock_guard<std::mutex> lk(mtx_);
    if (fd_ < 0) return Result::Err(std::string("I2C bus not open"));
    if (len == 0 || len > 8192) return Result::Err(std::string("invalid block length"));
    std::vector<std::uint8_t> w = {reg};
    std::vector<std::uint8_t> r(len);
    if (auto status = transactLocked(w, r, true); status.isErr()) return Result::Err(status.error());
    return Result::Ok(std::move(r));
}

OpResult I2cBus::writeBlock(std::uint8_t reg, const std::vector<std::uint8_t>& data)
{
    std::lock_guard<std::mutex> lk(mtx_);
    if (fd_ < 0) return Result::Err(std::string("I2C bus not open"));
    if (data.empty() || data.size() > 8191) return Result::Err(std::string("invalid block length"));
    std::vector<std::uint8_t> w;
    w.reserve(1 + data.size());
    w.push_back(reg);
    w.insert(w.end(), data.begin(), data.end());
    std::vector<std::uint8_t> r;
    return transactLocked(w, r, false);
}

OpResult I2cBus::writeRaw(const std::vector<std::uint8_t>& data)
{
    std::lock_guard<std::mutex> lk(mtx_);
    if (fd_ < 0) return Result::Err(std::string("I2C bus not open"));
    if (data.empty() || data.size() > 65535) return Result::Err(std::string("invalid I2C write length"));
    std::vector<std::uint8_t> w = data;
    std::vector<std::uint8_t> r;
    return transactLocked(w, r, false);
}

Result::Result<std::vector<std::uint8_t>> I2cBus::readRaw(std::size_t len)
{
    std::lock_guard<std::mutex> lk(mtx_);
    if (fd_ < 0) return Result::Err(std::string("I2C bus not open"));
    if (len == 0 || len > 8192) return Result::Err(std::string("invalid read length"));
    std::vector<std::uint8_t> w;
    std::vector<std::uint8_t> r(len);
    if (auto status = transactLocked(w, r, true); status.isErr()) return Result::Err(status.error());
    return Result::Ok(std::move(r));
}

bool I2cBus::probe()
{
    std::lock_guard<std::mutex> lk(mtx_);
    if (fd_ < 0 || !validAddress()) return false;
    if (injected_) return checkInjectedFd(fd_).isOk();
    i2c_msg probe{};
    probe.addr = slave_addr_;
    i2c_rdwr_ioctl_data transaction{&probe, 1};
    return ::ioctl(fd_, I2C_RDWR, &transaction) == 1;
}

Result::Result<bool> I2cBus::probeRead()
{
    std::lock_guard<std::mutex> lk(mtx_);
    if (fd_ < 0) return Result::Err(std::string("I2C bus not open"));
    if (!validAddress()) return Result::Err(std::string("I2C address must be 0x03..0x77"));
    if (injected_) {
        if (auto r = checkInjectedFd(fd_); r.isErr()) return Result::Err(r.error());
        std::uint8_t byte = 0;
        std::vector<std::uint8_t> w;
        std::vector<std::uint8_t> rd(1);
        auto st = transactLocked(w, rd, true);
        (void)byte;
        return Result::Ok(st.isOk());
    }
    std::uint8_t byte = 0;
    i2c_msg msg{};
    msg.addr = slave_addr_;
    msg.flags = I2C_M_RD;
    msg.len = 1;
    msg.buf = &byte;
    i2c_rdwr_ioctl_data transaction{&msg, 1};
    if (::ioctl(fd_, I2C_RDWR, &transaction) == 1) return Result::Ok(true);
    if (errno == ENXIO || errno == EREMOTEIO) return Result::Ok(false);
    return Result::Err(errnoMsg("I2C probeRead failed"));
}

OpResult I2cBus::setSlaveAddress(std::uint8_t addr)
{
    std::lock_guard<std::mutex> lk(mtx_);
    if (!isValidAddress(addr))
        return Result::Err(std::string("I2C address must be 0x03..0x77"));
    slave_addr_ = addr;
    return {};
}

Result::Result<std::uint8_t> I2cBus::readRegister8At(std::uint8_t addr, std::uint8_t reg)
{
    std::lock_guard<std::mutex> lk(mtx_);
    if (fd_ < 0) return Result::Err(std::string("I2C bus not open"));
    std::vector<std::uint8_t> w = {reg};
    std::vector<std::uint8_t> r(1);
    if (auto status = transactLocked(addr, w, r, true); status.isErr()) return Result::Err(status.error());
    return Result::Ok(r[0]);
}

OpResult I2cBus::writeRegister8At(std::uint8_t addr, std::uint8_t reg, std::uint8_t value)
{
    std::lock_guard<std::mutex> lk(mtx_);
    if (fd_ < 0) return Result::Err(std::string("I2C bus not open"));
    std::vector<std::uint8_t> w = {reg, value};
    std::vector<std::uint8_t> r;
    return transactLocked(addr, w, r, false);
}

// ==================== SpiBus ====================

OpResult SpiBus::open()
{
    std::lock_guard<std::mutex> lock(mtx_);
    if (injected_) return checkInjectedFd(fd_);
    if (fd_ >= 0) return OpResult();
    if (device_.empty() || device_.find('\0') != std::string::npos)
        return Result::Err(std::string("invalid SPI device path"));
    int fd = ::open(device_.c_str(), O_RDWR | O_CLOEXEC);
    if (fd < 0) return Result::Err(errnoMsg("open spi device failed"));
    fd_ = fd;
    own_fd_ = true;
    return OpResult();
}

void SpiBus::close()
{
    std::lock_guard<std::mutex> lk(mtx_);
    if (fd_ >= 0 && own_fd_) ::close(fd_);
    fd_ = -1;
}

OpResult SpiBus::setMode(std::uint8_t mode)
{
    std::lock_guard<std::mutex> lk(mtx_);
    if (fd_ < 0) return Result::Err(std::string("SPI bus not open"));
    if (mode > 3) return Result::Err(std::string("SPI mode must be 0..3"));
    if (injected_) {
        mode_ = static_cast<std::uint8_t>(detail::withMode(mode_, mode));
        return {};
    }
#if defined(SPI_IOC_RD_MODE32) && defined(SPI_IOC_WR_MODE32)
    std::uint32_t flags32 = 0;
    if (::ioctl(fd_, SPI_IOC_RD_MODE32, &flags32) >= 0) {
        flags32 = detail::withMode(flags32, mode);
        if (::ioctl(fd_, SPI_IOC_WR_MODE32, &flags32) < 0)
            return Result::Err(errnoMsg("setMode failed"));
        return {};
    }
    if (errno != ENOTTY) return Result::Err(errnoMsg("read SPI mode failed"));
#endif
    std::uint8_t flags = 0;
    if (::ioctl(fd_, SPI_IOC_RD_MODE, &flags) < 0)
        return Result::Err(errnoMsg("read SPI mode failed"));
    flags = static_cast<std::uint8_t>(detail::withMode(flags, mode));
    if (::ioctl(fd_, SPI_IOC_WR_MODE, &flags) < 0)
        return Result::Err(errnoMsg("setMode failed"));
    return OpResult();
}

OpResult SpiBus::setBitsPerWord(std::uint8_t bits)
{
    std::lock_guard<std::mutex> lk(mtx_);
    if (fd_ < 0) return Result::Err(std::string("SPI bus not open"));
    if (bits == 0) return Result::Err(std::string("bits per word must be > 0"));
    if (!injected_ && ::ioctl(fd_, SPI_IOC_WR_BITS_PER_WORD, &bits) < 0)
        return Result::Err(errnoMsg("setBitsPerWord failed"));
    if (injected_) bits_ = bits;
    return OpResult();
}

OpResult SpiBus::setSpeedHz(std::uint32_t hz)
{
    std::lock_guard<std::mutex> lk(mtx_);
    if (fd_ < 0) return Result::Err(std::string("SPI bus not open"));
    if (hz == 0) return Result::Err(std::string("speed must be > 0"));
    if (!injected_ && ::ioctl(fd_, SPI_IOC_WR_MAX_SPEED_HZ, &hz) < 0)
        return Result::Err(errnoMsg("setSpeedHz failed"));
    if (injected_) speed_hz_ = hz;
    return OpResult();
}

OpResult SpiBus::setLsbFirst(bool lsb)
{
    std::lock_guard<std::mutex> lk(mtx_);
    if (fd_ < 0) return Result::Err(std::string("SPI bus not open"));
    std::uint8_t v = lsb ? 1 : 0;
    if (injected_)
        mode_ = static_cast<std::uint8_t>((mode_ & ~SPI_LSB_FIRST) | (lsb ? SPI_LSB_FIRST : 0));
    else if (::ioctl(fd_, SPI_IOC_WR_LSB_FIRST, &v) < 0)
        return Result::Err(errnoMsg("setLsbFirst failed"));
    return OpResult();
}

int SpiBus::mode() const
{
    std::lock_guard<std::mutex> lk(mtx_);
    if (fd_ < 0) return -1;
    std::uint8_t m = mode_;
    if (!injected_ && ::ioctl(fd_, SPI_IOC_RD_MODE, &m) < 0) return -1;
    return m & (SPI_CPOL | SPI_CPHA);
}

int SpiBus::bitsPerWord() const
{
    std::lock_guard<std::mutex> lk(mtx_);
    if (fd_ < 0) return -1;
    if (injected_) return bits_;
    std::uint8_t b = 0;
    return ::ioctl(fd_, SPI_IOC_RD_BITS_PER_WORD, &b) >= 0 ? b : -1;
}

Result::Result<std::uint32_t> SpiBus::speedHzExact() const
{
    std::lock_guard<std::mutex> lk(mtx_);
    if (fd_ < 0) return Result::Err(std::string("SPI bus not open"));
    std::uint32_t h = speed_hz_;
    if (!injected_ && ::ioctl(fd_, SPI_IOC_RD_MAX_SPEED_HZ, &h) < 0)
        return Result::Err(errnoMsg("read SPI speed failed"));
    return Result::Ok(h);
}

int SpiBus::speedHz() const
{
    const auto speed = speedHzExact();
    if (speed.isErr()) return -1;
    const auto h = speed.value();
    // uint32 -> int 直接转换在 > INT_MAX Hz 时会变成负数，饱和到 INT_MAX
    return h > static_cast<std::uint32_t>(std::numeric_limits<int>::max())
               ? std::numeric_limits<int>::max() : static_cast<int>(h);
}

OpResult SpiBus::transferLocked(const std::uint8_t* tx, std::uint8_t* rx,
                                std::size_t size, std::uint32_t speed_hz)
{
    if (injected_)
        return injectedTransfer(fd_, tx, tx ? size : 0, rx, rx ? size : 0);

    auto tr = detail::spiMessage(tx, rx, size, speed_hz);
    return detail::checkCount("SPI_IOC_MESSAGE", size, ::ioctl(fd_, SPI_IOC_MESSAGE(1), &tr));
}

Result::Result<std::vector<std::uint8_t>> SpiBus::transfer(
    const std::vector<std::uint8_t>& tx, std::uint32_t speed_hz)
{
    std::lock_guard<std::mutex> lk(mtx_);
    if (fd_ < 0) return Result::Err(std::string("SPI bus not open"));
    if (!detail::validSpiLength(tx.size())) return Result::Err(std::string("invalid transfer length"));
    std::vector<std::uint8_t> rx(tx.size());
    auto status = transferLocked(tx.data(), rx.data(), tx.size(), speed_hz);
    if (status.isErr()) return Result::Err(status.error());
    return Result::Ok(std::move(rx));
}

OpResult SpiBus::transferBatch(const std::vector<SpiSegment>& segments)
{
    std::lock_guard<std::mutex> lk(mtx_);
    if (fd_ < 0) return Result::Err(std::string("SPI bus not open"));
    if (segments.empty()) return Result::Err(std::string("SPI segment list is empty"));
    std::size_t totalBytes = 0;
    for (const auto& seg : segments)
    {
        if (!detail::validSpiLength(seg.len))
            return Result::Err(std::string("invalid SPI segment length"));
        if (!seg.tx && !seg.rx)
            return Result::Err(std::string("SPI segment requires tx or rx buffer"));
        if (seg.len > static_cast<std::size_t>(std::numeric_limits<int>::max()) - totalBytes)
            return Result::Err(std::string("SPI batch total length overflow"));
        totalBytes += seg.len;
    }
    if (injected_)
    {
        for (const auto& seg : segments)
        {
            auto st = injectedTransfer(fd_, seg.tx, seg.tx ? seg.len : 0,
                                       seg.rx, seg.rx ? seg.len : 0);
            if (st.isErr()) return st;
        }
        return {};
    }
    std::vector<spi_ioc_transfer> trs;
    trs.reserve(segments.size());
    for (const auto& seg : segments)
    {
        trs.push_back(detail::spiMessage(seg.tx, seg.rx, seg.len, seg.speed_hz,
                                         seg.delay_usecs, seg.cs_change));
    }
    const auto req = static_cast<unsigned long>(SPI_IOC_MESSAGE(static_cast<unsigned int>(trs.size())));
    return detail::checkCount("SPI_IOC_MESSAGE", totalBytes, ::ioctl(fd_, req, trs.data()));
}

OpResult SpiBus::write(const std::vector<std::uint8_t>& tx)
{
    std::lock_guard<std::mutex> lk(mtx_);
    if (fd_ < 0) return Result::Err(std::string("SPI bus not open"));
    if (!detail::validSpiLength(tx.size())) return Result::Err(std::string("invalid write length"));
    return transferLocked(tx.data(), nullptr, tx.size(), 0);
}

Result::Result<std::vector<std::uint8_t>> SpiBus::read(std::size_t len)
{
    std::lock_guard<std::mutex> lk(mtx_);
    if (fd_ < 0) return Result::Err(std::string("SPI bus not open"));
    if (len == 0 || len > 4096) return Result::Err(std::string("invalid read length"));
    std::vector<std::uint8_t> rx(len);
    auto status = transferLocked(nullptr, rx.data(), len, 0);
    if (status.isErr()) return Result::Err(status.error());
    return Result::Ok(std::move(rx));
}

Result::Result<std::vector<std::uint8_t>> SpiBus::readLarge(std::size_t len)
{
    constexpr std::size_t kMaxLargeSpiRead = 1024u * 1024u;
    std::lock_guard<std::mutex> lk(mtx_);
    if (fd_ < 0) return Result::Err(std::string("SPI bus not open"));
    if (len == 0 || len > kMaxLargeSpiRead) return Result::Err(std::string("invalid read length"));
    std::vector<std::uint8_t> rx(len);
    auto status = transferLocked(nullptr, rx.data(), len, 0);
    if (status.isErr()) return Result::Err(status.error());
    return Result::Ok(std::move(rx));
}

} // namespace Bus
} // namespace LSX_LIB

#endif
