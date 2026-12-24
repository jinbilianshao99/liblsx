/**
 * @file Aead.h
 * @brief RFC 8439 ChaCha20-Poly1305 AEAD 认证加密接口（纯 C++17，无外部依赖）
 */
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace LSX_LIB {
namespace Crypto {

inline constexpr std::size_t kChaChaKeySize = 32;
inline constexpr std::size_t kChaChaNonceSize = 12;
inline constexpr std::size_t kPoly1305TagSize = 16;

/**
 * @brief 零堆分配 ChaCha20-Poly1305 加密与认证。
 * @details 支持原地加密（ciphertext == plaintext）。len/aadLen 为 0 时对应指针可为 nullptr。
 */
bool chacha20Poly1305Seal(const std::uint8_t key[kChaChaKeySize],
                          const std::uint8_t nonce[kChaChaNonceSize],
                          const std::uint8_t* aad, std::size_t aadLen,
                          const std::uint8_t* plaintext, std::size_t len,
                          std::uint8_t* ciphertext,
                          std::uint8_t tag[kPoly1305TagSize]) noexcept;

/**
 * @brief 零堆分配 ChaCha20-Poly1305 验签与解密（常数时间先验签再解密）。
 * @details 验签失败时返回 false 且不向 plaintext 输出未认证数据。支持原地解密。
 */
bool chacha20Poly1305Open(const std::uint8_t key[kChaChaKeySize],
                          const std::uint8_t nonce[kChaChaNonceSize],
                          const std::uint8_t* aad, std::size_t aadLen,
                          const std::uint8_t* ciphertext, std::size_t len,
                          const std::uint8_t tag[kPoly1305TagSize],
                          std::uint8_t* plaintext) noexcept;

/// 便捷向量接口：key 须为 32 字节、nonce 须为 12 字节。
bool chacha20Poly1305Encrypt(const std::vector<std::uint8_t>& key,
                             const std::vector<std::uint8_t>& nonce,
                             const std::vector<std::uint8_t>& aad,
                             const std::vector<std::uint8_t>& plaintext,
                             std::vector<std::uint8_t>& ciphertextOut,
                             std::array<std::uint8_t, kPoly1305TagSize>& tagOut);

/// 便捷向量接口：验签失败返回 false 并清空 plaintextOut。
bool chacha20Poly1305Decrypt(const std::vector<std::uint8_t>& key,
                             const std::vector<std::uint8_t>& nonce,
                             const std::vector<std::uint8_t>& aad,
                             const std::vector<std::uint8_t>& ciphertext,
                             const std::array<std::uint8_t, kPoly1305TagSize>& tag,
                             std::vector<std::uint8_t>& plaintextOut);

} // namespace Crypto
} // namespace LSX_LIB
