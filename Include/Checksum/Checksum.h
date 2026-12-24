/**
 * @file Checksum.h
 * @brief LIBLSX 工具库 - 校验算法模块（嵌入式通信常用）
 * @details 提供 LSX_LIB::Checksum 命名空间下的纯头文件校验算法（兼容 -fno-exceptions -fno-rtti）：
 *  - CRC8（多项式 0x07，init 0x00，uint8_t 查表）
 *  - CRC16/Modbus（多项式 0xA001，init 0xFFFF，uint16_t 查表）
 *  - CRC16/CCITT-FALSE（多项式 0x1021，init 0xFFFF，uint16_t 查表）
 *  - CRC32/ISO-HDLC（多项式 0xEDB88320，Slicing-by-4）
 *  - CRC32C/Castagnoli（多项式 0x82F63B78，Slicing-by-4）
 *  - 累加和、异或校验、补码校验、Fletcher16（分块取模优化）
 */
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace LSX_LIB {
namespace Checksum {

namespace detail {

template <typename T, std::size_t N, typename Generator>
constexpr auto makeTable(Generator gen)
{
    std::array<T, N> t{};
    for (std::uint32_t i = 0; i < N; ++i) t[i] = static_cast<T>(gen(i));
    return t;
}

constexpr auto makeSlice4Table(std::uint32_t poly)
{
    std::array<std::array<std::uint32_t, 256>, 4> t{};
    for (std::uint32_t i = 0; i < 256; ++i)
    {
        std::uint32_t c = i;
        for (int k = 0; k < 8; ++k) c = (c & 1u) ? (poly ^ (c >> 1)) : (c >> 1);
        t[0][i] = c;
    }
    for (std::size_t s = 1; s < 4; ++s)
    {
        for (std::uint32_t i = 0; i < 256; ++i)
        {
            const std::uint32_t prev = t[s - 1][i];
            t[s][i] = (prev >> 8) ^ t[0][prev & 0xFFu];
        }
    }
    return t;
}

inline std::uint32_t updateReflectedSlice4(
    std::uint32_t c,
    const std::uint8_t* data,
    std::size_t len,
    const std::array<std::array<std::uint32_t, 256>, 4>& table) noexcept
{
    if (!data || len == 0) return c;
    while (len >= 4)
    {
        const std::uint32_t word = static_cast<std::uint32_t>(data[0]) |
                                   (static_cast<std::uint32_t>(data[1]) << 8) |
                                   (static_cast<std::uint32_t>(data[2]) << 16) |
                                   (static_cast<std::uint32_t>(data[3]) << 24);
        c ^= word;
        c = table[3][c & 0xFFu] ^
            table[2][(c >> 8) & 0xFFu] ^
            table[1][(c >> 16) & 0xFFu] ^
            table[0][(c >> 24) & 0xFFu];
        data += 4;
        len -= 4;
    }
    while (len-- > 0)
    {
        c = table[0][(c ^ *data++) & 0xFFu] ^ (c >> 8);
    }
    return c;
}

// CRC8: poly 0x07 (x^8+x^2+x+1), MSB-first
inline constexpr auto crc8_table = makeTable<std::uint8_t, 256>([](std::uint32_t i) {
    std::uint32_t c = i;
    for (int k = 0; k < 8; ++k) c = (c & 0x80u) ? ((c << 1) ^ 0x07u) : (c << 1);
    return c & 0xFFu;
});

// CRC32/ISO-HDLC reflected poly 0xEDB88320 (Slicing-by-4)
inline constexpr auto crc32_slice4 = makeSlice4Table(0xEDB88320u);

// CRC32C/Castagnoli reflected poly 0x82F63B78 (Slicing-by-4)
inline constexpr auto crc32c_slice4 = makeSlice4Table(0x82F63B78u);

// CRC16/Modbus reflected poly 0xA001
inline constexpr auto crc16_modbus_table = makeTable<std::uint16_t, 256>([](std::uint32_t i) {
    std::uint32_t c = i;
    for (int k = 0; k < 8; ++k) c = (c & 1u) ? (0xA001u ^ (c >> 1)) : (c >> 1);
    return c & 0xFFFFu;
});

// CRC16/CCITT-FALSE poly 0x1021, MSB-first
inline constexpr auto crc16_ccitt_table = makeTable<std::uint16_t, 256>([](std::uint32_t i) {
    std::uint32_t c = i << 8;
    for (int k = 0; k < 8; ++k) c = (c & 0x8000u) ? ((c << 1) ^ 0x1021u) : (c << 1);
    return c & 0xFFFFu;
});

} // namespace detail

// ---------- CRC8 ----------

class Crc8
{
public:
    void reset() noexcept { crc_ = 0; }
    void update(const std::uint8_t* data, std::size_t len) noexcept
    {
        for (std::size_t i = 0; i < len; ++i)
            crc_ = detail::crc8_table[(crc_ ^ data[i]) & 0xFFu];
    }
    std::uint8_t value() const noexcept { return crc_; }
    static std::uint8_t calc(const std::uint8_t* d, std::size_t n) noexcept
    {
        Crc8 c; c.update(d, n); return c.value();
    }
private:
    std::uint8_t crc_ = 0;
};

// ---------- CRC16 Modbus ----------

class Crc16Modbus
{
public:
    void reset() noexcept { crc_ = 0xFFFFu; }
    void update(const std::uint8_t* data, std::size_t len) noexcept
    {
        for (std::size_t i = 0; i < len; ++i)
            crc_ = static_cast<std::uint16_t>((crc_ >> 8) ^
                detail::crc16_modbus_table[(crc_ ^ data[i]) & 0xFFu]);
    }
    std::uint16_t value() const noexcept { return crc_; }
    /// 按 Modbus 线上顺序返回两个独立字节，与宿主字节序无关。
    std::array<std::uint8_t, 2> wireBytes() const noexcept
    {
        return {static_cast<std::uint8_t>(crc_), static_cast<std::uint8_t>(crc_ >> 8)};
    }
    /// 兼容接口：始终返回交换高低字节后的整数。不要直接发该整数的内存。
    std::uint16_t littleEndian() const noexcept
    {
        return static_cast<std::uint16_t>((crc_ << 8) | (crc_ >> 8));
    }
    static std::uint16_t calc(const std::uint8_t* d, std::size_t n) noexcept
    {
        Crc16Modbus c; c.update(d, n); return c.value();
    }
private:
    std::uint16_t crc_ = 0xFFFFu;
};

// ---------- CRC16 CCITT-FALSE ----------

class Crc16CcittFalse
{
public:
    void reset() noexcept { crc_ = 0xFFFFu; }
    void update(const std::uint8_t* data, std::size_t len) noexcept
    {
        for (std::size_t i = 0; i < len; ++i)
            crc_ = static_cast<std::uint16_t>((crc_ << 8) ^
                detail::crc16_ccitt_table[((crc_ >> 8) ^ data[i]) & 0xFFu]);
    }
    std::uint16_t value() const noexcept { return crc_; }
    static std::uint16_t calc(const std::uint8_t* d, std::size_t n) noexcept
    {
        Crc16CcittFalse c; c.update(d, n); return c.value();
    }
private:
    std::uint16_t crc_ = 0xFFFFu;
};

// ---------- CRC32 / ISO-HDLC ----------

class Crc32
{
public:
    void reset() noexcept { crc_ = 0xFFFFFFFFu; }
    void update(const std::uint8_t* data, std::size_t len) noexcept
    {
        crc_ = detail::updateReflectedSlice4(crc_, data, len, detail::crc32_slice4);
    }
    std::uint32_t value() const noexcept { return crc_ ^ 0xFFFFFFFFu; }
    static std::uint32_t calc(const std::uint8_t* d, std::size_t n) noexcept
    {
        Crc32 c; c.update(d, n); return c.value();
    }
private:
    std::uint32_t crc_ = 0xFFFFFFFFu;
};

// ---------- CRC32C / Castagnoli ----------

class Crc32c
{
public:
    void reset() noexcept { crc_ = 0xFFFFFFFFu; }
    void update(const std::uint8_t* data, std::size_t len) noexcept
    {
        crc_ = detail::updateReflectedSlice4(crc_, data, len, detail::crc32c_slice4);
    }
    std::uint32_t value() const noexcept { return crc_ ^ 0xFFFFFFFFu; }
    static std::uint32_t calc(const std::uint8_t* d, std::size_t n) noexcept
    {
        Crc32c c; c.update(d, n); return c.value();
    }
private:
    std::uint32_t crc_ = 0xFFFFFFFFu;
};

// ---------- 简单校验 ----------

/// 累加和（8 位回卷）
inline std::uint8_t sum8(const std::uint8_t* d, std::size_t n) noexcept
{
    std::uint8_t s = 0;
    for (std::size_t i = 0; i < n; ++i) s = static_cast<std::uint8_t>(s + d[i]);
    return s;
}

/// 累加和取补（使整帧含校验字节之和为 0）
inline std::uint8_t sum8Complement(const std::uint8_t* d, std::size_t n) noexcept
{
    return static_cast<std::uint8_t>(0 - sum8(d, n));
}

/// 异或校验
inline std::uint8_t xor8(const std::uint8_t* d, std::size_t n) noexcept
{
    std::uint8_t x = 0;
    for (std::size_t i = 0; i < n; ++i) x ^= d[i];
    return x;
}

/// Fletcher-16（分块归约：每 20 字节取模 255，确保 uint16_t 累加绝不溢出）
inline std::uint16_t fletcher16(const std::uint8_t* d, std::size_t n) noexcept
{
    std::uint32_t s1 = 0, s2 = 0;
    std::size_t i = 0;
    while (i < n)
    {
        const std::size_t chunk = (n - i) < 20u ? (n - i) : 20u;
        for (std::size_t k = 0; k < chunk; ++k)
        {
            s1 += d[i + k];
            s2 += s1;
        }
        s1 %= 255u;
        s2 %= 255u;
        i += chunk;
    }
    return static_cast<std::uint16_t>((s2 << 8) | s1);
}

} // namespace Checksum
} // namespace LSX_LIB
