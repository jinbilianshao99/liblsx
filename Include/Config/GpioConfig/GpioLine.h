#pragma once

#include "Result/Result.h"

#include <cerrno>
#include <cstdint>
#include <cstring>
#include <string>

#ifdef __linux__
#include <fcntl.h>
#include <linux/gpio.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <unistd.h>
#endif

namespace LSX_LIB::Config {

enum class GpioDirection { Input, Output };
enum class GpioEdge { None, Rising, Falling, Both };
enum class GpioBias { Default, PullUp, PullDown, Disabled };

enum class GpioError {
    Unsupported,
    InvalidArg,
    NotOpen,
    Timeout,
    Io
};

struct GpioLineConfig {
    std::uint32_t offset = 0;
    GpioDirection direction = GpioDirection::Input;
    GpioEdge edge = GpioEdge::None;
    GpioBias bias = GpioBias::Default;
    bool activeLow = false;
    bool initialValue = false;
    std::string consumer = "liblsx";
};

struct GpioEvent {
    bool rising = false;
    std::uint64_t timestampNs = 0;
};

/**
 * @brief Linux GPIO chardev v2 行封装（/dev/gpiochipN）。
 * @details 内核头文件缺少 GPIO_V2_GET_LINE_IOCTL（如旧版交叉编译 sysroot）时自动降级返回 Unsupported。
 */
class GpioLine {
public:
    GpioLine() = default;
    GpioLine(const GpioLine&) = delete;
    GpioLine& operator=(const GpioLine&) = delete;

    GpioLine(GpioLine&& other) noexcept : fd_(other.fd_), own_(other.own_) {
        other.fd_ = -1;
        other.own_ = false;
    }

    GpioLine& operator=(GpioLine&& other) noexcept {
        if (this != &other) {
            close();
            fd_ = other.fd_;
            own_ = other.own_;
            other.fd_ = -1;
            other.own_ = false;
        }
        return *this;
    }

    ~GpioLine() { close(); }

    bool isOpen() const noexcept { return fd_ >= 0; }

    void close() noexcept {
#ifdef __linux__
        if (fd_ >= 0 && own_) ::close(fd_);
#endif
        fd_ = -1;
        own_ = false;
    }

    static GpioLine fromFdForTesting(int lineFd, bool own = true) noexcept {
        GpioLine line;
        line.fd_ = lineFd;
        line.own_ = own;
        return line;
    }

    static Result::Result<GpioLine, GpioError> open(const std::string& chipPath,
                                                    const GpioLineConfig& cfg) {
#if defined(__linux__) && defined(GPIO_V2_GET_LINE_IOCTL)
        if (chipPath.empty() || chipPath.find('\0') != std::string::npos) {
            return Result::Err(GpioError::InvalidArg);
        }
        int openFlags = O_RDONLY;
#ifdef O_CLOEXEC
        openFlags |= O_CLOEXEC;
#endif
        const int chipFd = ::open(chipPath.c_str(), openFlags);
        if (chipFd < 0) return Result::Err(GpioError::Io);
#ifndef O_CLOEXEC
        (void)::fcntl(chipFd, F_SETFD, FD_CLOEXEC);
#endif

        gpio_v2_line_request req{};
        req.offsets[0] = cfg.offset;
        req.num_lines = 1;
        if (!cfg.consumer.empty()) {
            const std::size_t n = cfg.consumer.size() < (GPIO_MAX_NAME_SIZE - 1)
                ? cfg.consumer.size() : (GPIO_MAX_NAME_SIZE - 1);
            std::memcpy(req.consumer, cfg.consumer.data(), n);
        }

        if (cfg.direction == GpioDirection::Output) {
            req.config.flags |= GPIO_V2_LINE_FLAG_OUTPUT;
            req.config.num_attrs = 1;
            req.config.attrs[0].mask = 1ULL;
            req.config.attrs[0].attr.id = GPIO_V2_LINE_ATTR_ID_OUTPUT_VALUES;
            req.config.attrs[0].attr.values = cfg.initialValue ? 1ULL : 0ULL;
        } else {
            req.config.flags |= GPIO_V2_LINE_FLAG_INPUT;
            if (cfg.edge == GpioEdge::Rising) req.config.flags |= GPIO_V2_LINE_FLAG_EDGE_RISING;
            else if (cfg.edge == GpioEdge::Falling) req.config.flags |= GPIO_V2_LINE_FLAG_EDGE_FALLING;
            else if (cfg.edge == GpioEdge::Both) {
                req.config.flags |= (GPIO_V2_LINE_FLAG_EDGE_RISING | GPIO_V2_LINE_FLAG_EDGE_FALLING);
            }
        }
        if (cfg.activeLow) req.config.flags |= GPIO_V2_LINE_FLAG_ACTIVE_LOW;
        if (cfg.bias == GpioBias::PullUp) req.config.flags |= GPIO_V2_LINE_FLAG_BIAS_PULL_UP;
        else if (cfg.bias == GpioBias::PullDown) req.config.flags |= GPIO_V2_LINE_FLAG_BIAS_PULL_DOWN;
        else if (cfg.bias == GpioBias::Disabled) req.config.flags |= GPIO_V2_LINE_FLAG_BIAS_DISABLED;

        const int rc = ::ioctl(chipFd, GPIO_V2_GET_LINE_IOCTL, &req);
        ::close(chipFd);
        if (rc < 0 || req.fd < 0) return Result::Err(GpioError::Io);
        (void)::fcntl(req.fd, F_SETFD, FD_CLOEXEC);
        GpioLine line;
        line.fd_ = req.fd;
        line.own_ = true;
        return Result::Ok(std::move(line));
#else
        (void)chipPath;
        (void)cfg;
        return Result::Err(GpioError::Unsupported);
#endif
    }

    Result::Result<bool, GpioError> getValue() const {
#if defined(__linux__) && defined(GPIO_V2_GET_LINE_IOCTL)
        if (fd_ < 0) return Result::Err(GpioError::NotOpen);
        gpio_v2_line_values vals{};
        vals.mask = 1ULL;
        if (::ioctl(fd_, GPIO_V2_LINE_GET_VALUES_IOCTL, &vals) < 0) {
            return Result::Err(GpioError::Io);
        }
        return Result::Ok((vals.bits & 1ULL) != 0);
#else
        return Result::Err(GpioError::Unsupported);
#endif
    }

    Result::Result<void, GpioError> setValue(bool high) const {
#if defined(__linux__) && defined(GPIO_V2_GET_LINE_IOCTL)
        if (fd_ < 0) return Result::Err(GpioError::NotOpen);
        gpio_v2_line_values vals{};
        vals.mask = 1ULL;
        vals.bits = high ? 1ULL : 0ULL;
        if (::ioctl(fd_, GPIO_V2_LINE_SET_VALUES_IOCTL, &vals) < 0) {
            return Result::Err(GpioError::Io);
        }
        return {};
#else
        (void)high;
        return Result::Err(GpioError::Unsupported);
#endif
    }

    Result::Result<GpioEvent, GpioError> waitEvent(int timeout_ms) const {
#if defined(__linux__) && defined(GPIO_V2_GET_LINE_IOCTL)
        if (fd_ < 0) return Result::Err(GpioError::NotOpen);
        pollfd pfd{fd_, POLLIN, 0};
        for (;;) {
            const int ready = ::poll(&pfd, 1, timeout_ms);
            if (ready == 0) return Result::Err(GpioError::Timeout);
            if (ready < 0) {
                if (errno == EINTR) continue;
                return Result::Err(GpioError::Io);
            }
            if (!(pfd.revents & POLLIN)) return Result::Err(GpioError::Io);
            gpio_v2_line_event ev{};
            const ssize_t n = ::read(fd_, &ev, sizeof(ev));
            if (n < 0 && errno == EINTR) continue;
            if (n != static_cast<ssize_t>(sizeof(ev))) return Result::Err(GpioError::Io);
            GpioEvent out;
            out.rising = (ev.id == GPIO_V2_LINE_EVENT_RISING_EDGE);
            out.timestampNs = ev.timestamp_ns;
            return Result::Ok(out);
        }
#else
        (void)timeout_ms;
        return Result::Err(GpioError::Unsupported);
#endif
    }

private:
    int fd_ = -1;
    bool own_ = false;
};

} // namespace LSX_LIB::Config
