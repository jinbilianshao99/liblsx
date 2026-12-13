// Internal Linux descriptor helpers, shared with the hardware-free contract tests.
#pragma once

#include "Bus/Bus.h"
#include <cerrno>
#include <cstddef>
#include <cstring>
#include <limits>
#include <linux/spi/spidev.h>

namespace LSX_LIB::Bus::detail {

inline std::string errnoMsg(const char* what, int e = errno)
{
    return std::string(what) + ": " + std::strerror(e) + " (errno=" + std::to_string(e) + ")";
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
                                   std::size_t size, std::uint32_t speed)
{
    spi_ioc_transfer tr{};
    if (tx) tr.tx_buf = reinterpret_cast<std::uintptr_t>(tx);
    if (rx) tr.rx_buf = reinterpret_cast<std::uintptr_t>(rx);
    tr.len = static_cast<std::uint32_t>(size);
    tr.speed_hz = speed;
    return tr;
}
} // namespace LSX_LIB::Bus::detail
