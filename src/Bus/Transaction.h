// Internal Linux descriptor helpers, shared with the hardware-free contract tests.
#pragma once

#include "Bus/Bus.h"
#include <cerrno>
#include <cstddef>
#include <cstring>
#include <limits>
#include <linux/spi/spidev.h>

namespace LSX_LIB::Bus::detail {

namespace strerr_impl {
inline const char* format(int /*rc*/, const char* buf, int e) noexcept {
    return buf[0] ? buf : (e == 0 ? "success" : "unknown error");
}
inline const char* format(const char* result, const char* buf, int /*e*/) noexcept {
    return result ? result : buf;
}
} // namespace strerr_impl

inline std::string errnoMsg(const char* what, int e = errno)
{
    char buf[128]{};
    // Overload resolution handles both XSI (int) and GNU (char*) strerror_r portably.
    const char* text = strerr_impl::format(::strerror_r(e, buf, sizeof(buf)), buf, e);
    return std::string(what) + ": " + text + " (errno=" + std::to_string(e) + ")";
}

// A short transfer can already have side effects, so report it and never retry.
inline OpResult checkCount(const char* what, std::size_t expected, std::ptrdiff_t actual)
{
    if (actual < 0) return Result::Err(errnoMsg(what));
    if (static_cast<std::size_t>(actual) != expected)
        return Result::Err(std::string(what) + ": incomplete (expected=" +
                           std::to_string(expected) + ", actual=" + std::to_string(actual) + ")");
    return {};
}

// spidev exposes a 32-bit length, but returns the completed byte count as int.
constexpr bool validSpiLength(std::size_t size)
{
    return size != 0 && size <= std::numeric_limits<std::uint32_t>::max() &&
           size <= static_cast<std::size_t>(std::numeric_limits<int>::max());
}

constexpr std::uint32_t withMode(std::uint32_t flags, std::uint8_t mode)
{
    return (flags & ~std::uint32_t{SPI_CPOL | SPI_CPHA}) | mode;
}

// Zero speed/bits means use the current device settings (also after reopening).
inline spi_ioc_transfer spiMessage(const std::uint8_t* tx, std::uint8_t* rx,
                                   std::size_t size, std::uint32_t speed,
                                   std::uint16_t delay_usecs = 0, bool cs_change = false)
{
    spi_ioc_transfer tr{};
    if (tx) tr.tx_buf = reinterpret_cast<std::uintptr_t>(tx);
    if (rx) tr.rx_buf = reinterpret_cast<std::uintptr_t>(rx);
    tr.len = static_cast<std::uint32_t>(size);
    tr.speed_hz = speed;
    tr.delay_usecs = delay_usecs;
    tr.cs_change = cs_change ? 1 : 0;
    return tr;
}
} // namespace LSX_LIB::Bus::detail
