/**
 * @file Random.h
 * @brief LIBLSX 工具库 - 操作系统加密安全随机数接口
 * @details Windows 下使用 BCryptGenRandom，Linux 下优先使用 getrandom(GRND_NONBLOCK)，
 *          其他 POSIX 平台或不支持 syscall 时回退到 /dev/urandom。
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace LSX_LIB {
namespace Crypto {

/// 向 out 填充 n 字节操作系统 CSPRNG 随机数据；失败返回 false（无弱回退）。
/// n == 0 时直接返回 true。out == nullptr && n > 0 返回 false。
bool randomFill(std::uint8_t* out, std::size_t n) noexcept;

/// 返回包含 n 字节操作系统 CSPRNG 随机数据的 vector；失败时抛出 std::runtime_error。
std::vector<std::uint8_t> randomBytes(std::size_t n);

} // namespace Crypto
} // namespace LSX_LIB
