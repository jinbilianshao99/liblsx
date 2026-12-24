#pragma once

#include <cstddef>
#include <cstdint>
#include <type_traits>

namespace LSX_LIB {
namespace Serialize {

/// 在未对齐的字节序列上读写固定宽度无符号整数，不依赖主机字节序。
/// 空指针或长度不足返回 false，目标保持原值。长度是从指针起可用的字节数。
namespace endian_detail {
template<class T>
using Word = std::enable_if_t<std::is_same<T, std::uint8_t>::value ||
                              std::is_same<T, std::uint16_t>::value ||
                              std::is_same<T, std::uint32_t>::value ||
                              std::is_same<T, std::uint64_t>::value, bool>;

template<bool Big, class T>
inline Word<T> read(const std::uint8_t* data, std::size_t length, T& result) noexcept
{
    if (!data || length < sizeof(T)) return false;
    // Promote narrow unsigned words to unsigned int before shifting to avoid signed int UB.
    using ShiftT = std::conditional_t<(sizeof(T) < sizeof(unsigned int)), unsigned int, T>;
    ShiftT value = 0;
    for (std::size_t i = 0; i < sizeof(T); ++i) {
        const auto index = Big ? sizeof(T) - 1 - i : i;
        value |= static_cast<ShiftT>(static_cast<ShiftT>(data[index]) << (8 * i));
    }
    result = static_cast<T>(value);
    return true;
}

template<bool Big, class T>
inline Word<T> write(std::uint8_t* data, std::size_t length, T value) noexcept
{
    if (!data || length < sizeof(T)) return false;
    for (std::size_t i = 0; i < sizeof(T); ++i) {
        const auto index = Big ? sizeof(T) - 1 - i : i;
        data[index] = static_cast<std::uint8_t>(value >> (8 * i));
    }
    return true;
}
} // namespace endian_detail

template<class T>
inline endian_detail::Word<T> readLE(const std::uint8_t* data, std::size_t length, T& result) noexcept
{
    return endian_detail::read<false>(data, length, result);
}

template<class T>
inline endian_detail::Word<T> readBE(const std::uint8_t* data, std::size_t length, T& result) noexcept
{
    return endian_detail::read<true>(data, length, result);
}

template<class T>
inline endian_detail::Word<T> writeLE(std::uint8_t* data, std::size_t length, T value) noexcept
{
    return endian_detail::write<false>(data, length, value);
}

template<class T>
inline endian_detail::Word<T> writeBE(std::uint8_t* data, std::size_t length, T value) noexcept
{
    return endian_detail::write<true>(data, length, value);
}

} // namespace Serialize
} // namespace LSX_LIB
