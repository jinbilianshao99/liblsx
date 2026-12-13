/**
 * @file Hash.h
 * @brief LIBLSX 工具库 - 摘要、MAC 与编码（纯实现，无第三方依赖）
 * @details 提供 LSX_LIB::Crypto 命名空间下的：
 *  - sha256 / sha256Hex：FIPS 180-4 SHA-256
 *  - hmacSha256：RFC 2104 HMAC-SHA256
 *  - base64Encode / base64Decode：RFC 4648
 *  - hexEncode / hexDecode：十六进制编解码
 *  - 等长输入逐字节比较（不替代平台侧信道评估）
 *
 * @author 连思鑫（jinbilianshao）
 * @date 2026-11-11
 * @version 1.0
 
 *
 * ### 线程安全 (@thread_safety)
 * 全部函数为纯计算（无共享状态），天然线程安全；constantTimeEquals 在等长时遍历全部字节。
 */
#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace LSX_LIB {
namespace Crypto {

/// SHA-256 摘要（32 字节）
std::array<std::uint8_t, 32> sha256(const std::uint8_t* data, std::size_t len);
inline std::array<std::uint8_t, 32> sha256(const std::vector<std::uint8_t>& d)
{
    return sha256(d.data(), d.size());
}
inline std::array<std::uint8_t, 32> sha256(const std::string& s)
{
    return sha256(reinterpret_cast<const std::uint8_t*>(s.data()), s.size());
}

/// SHA-256 十六进制字符串（小写，64 字符）
std::string sha256Hex(const std::uint8_t* data, std::size_t len);
inline std::string sha256Hex(const std::string& s)
{
    return sha256Hex(reinterpret_cast<const std::uint8_t*>(s.data()), s.size());
}

/// HMAC-SHA256（RFC 2104）
std::array<std::uint8_t, 32> hmacSha256(const std::uint8_t* key, std::size_t key_len,
                                        const std::uint8_t* data, std::size_t data_len);
inline std::array<std::uint8_t, 32> hmacSha256(const std::string& key,
                                               const std::string& data)
{
    return hmacSha256(reinterpret_cast<const std::uint8_t*>(key.data()), key.size(),
                      reinterpret_cast<const std::uint8_t*>(data.data()), data.size());
}
std::string hmacSha256Hex(const std::string& key, const std::string& data);

/// Base64（RFC 4648）
std::string base64Encode(const std::uint8_t* data, std::size_t len);
inline std::string base64Encode(const std::string& s)
{
    return base64Encode(reinterpret_cast<const std::uint8_t*>(s.data()), s.size());
}
enum class Base64Policy { AllowWhitespace, Canonical };
/// 加入状态：无值为格式错误；合法空串有值。分配异常向调用方传播。
/// 兼容模式接受空格、TAB、CR、LF；规范模式要求无空白且末组未用位为 0。
[[nodiscard]] std::optional<std::vector<std::uint8_t>>
base64DecodeChecked(const std::string& text, Base64Policy policy = Base64Policy::AllowWhitespace);
/// 兼容模式：空串和格式错误均返回空向量。
std::vector<std::uint8_t> base64Decode(const std::string& text);

/// 十六进制（小写输出；解码大小写均可）
std::string hexEncode(const std::uint8_t* data, std::size_t len);
inline std::string hexEncode(const std::vector<std::uint8_t>& d)
{
    return hexEncode(d.data(), d.size());
}
[[nodiscard]] std::optional<std::vector<std::uint8_t>> hexDecodeChecked(const std::string& text);
std::vector<std::uint8_t> hexDecode(const std::string& text);

/// 常量时间字节比较（长度不同立即返回 false）
bool constantTimeEquals(const std::uint8_t* a, std::size_t an,
                        const std::uint8_t* b, std::size_t bn);

} // namespace Crypto
} // namespace LSX_LIB
