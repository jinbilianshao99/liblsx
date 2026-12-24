#pragma once

#include <cstddef>

namespace LSX_LIB {
namespace Crypto {
namespace detail {

// 使用 volatile 逐字节清零，避免编译器把密钥/上下文擦除当作死存储优化掉。
inline void secureZero(void* p, std::size_t n) noexcept
{
    if (!p || n == 0) return;
    volatile unsigned char* bytes = static_cast<volatile unsigned char*>(p);
    while (n-- > 0) *bytes++ = 0;
}

} // namespace detail
} // namespace Crypto
} // namespace LSX_LIB
