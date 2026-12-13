/**
 * @file Aes.cpp
 * @brief AES C++ 封装实现（分发到 vendor 的 128/192/256 三实例）
 */
#include "Crypto/Aes.h"

#include <algorithm>
#include <utility>

namespace LSX_LIB {
namespace Crypto {

namespace
{
constexpr std::size_t kBlock = 16;
using Bytes = std::vector<std::uint8_t>;
} // namespace

Aes::Aes(const std::vector<std::uint8_t>& key) : key_(key)
{
    if (key.size() == 16) key_bits_ = 128;
    else if (key.size() == 24) key_bits_ = 192;
    else if (key.size() == 32) key_bits_ = 256;
}

Aes::Aes(const std::string& key)
    : Aes(std::vector<std::uint8_t>(key.begin(), key.end())) {}

Aes::Aes(Aes&& other) noexcept
    : key_(std::move(other.key_)), key_bits_(std::exchange(other.key_bits_, 0)) {}

Aes& Aes::operator=(Aes&& other) noexcept
{
    if (this != &other)
    {
        key_ = std::move(other.key_);
        key_bits_ = std::exchange(other.key_bits_, 0);
    }
    return *this;
}

std::vector<std::uint8_t> pkcs7Pad(const std::vector<std::uint8_t>& data, std::size_t block)
{
    if (block == 0 || block > 255) return {};
    std::size_t pad = block - (data.size() % block);
    if (pad > data.max_size() - data.size()) return {};
    Bytes out;
    out.reserve(data.size() + pad);
    out.insert(out.end(), data.begin(), data.end());
    out.resize(data.size() + pad, static_cast<std::uint8_t>(pad));
    return out;
}

bool pkcs7Unpad(std::vector<std::uint8_t>& data, std::size_t block)
{
    if (block == 0 || block > 255 || data.empty() || data.size() % block != 0) return false;
    std::uint8_t pad = data.back();
    if (pad == 0 || pad > block || pad > data.size()) return false;
    for (std::size_t i = data.size() - pad; i < data.size(); ++i)
        if (data[i] != pad) return false;
    data.resize(data.size() - pad);
    return true;
}

std::optional<Bytes> Aes::encryptChecked(const Bytes& data, AesMode mode, const Bytes& iv) const
{
    if (!valid()) return std::nullopt;
    switch (mode)
    {
    case AesMode::ECB:
    {
        if (data.empty() || data.size() % kBlock != 0) return std::nullopt;
        auto out = data;
        cryptEcb(out.data(), out.size(), true);
        return out;
    }
    case AesMode::CBC:
    {
        if (iv.size() != kBlock) return std::nullopt;
        auto out = pkcs7Pad(data);
        if (out.empty()) return std::nullopt;
        cryptCbc(out.data(), out.size(), iv.data(), true);
        return out;
    }
    case AesMode::CTR:
    {
        if (iv.size() != kBlock) return std::nullopt;
        auto out = data;
        if (!out.empty()) cryptCtr(out.data(), out.size(), iv.data());
        return out;
    }
    }
    return std::nullopt;
}

std::optional<Bytes> Aes::decryptChecked(const Bytes& data, AesMode mode, const Bytes& iv) const
{
    if (mode == AesMode::CTR) return encryptChecked(data, mode, iv);
    if (!valid() || data.empty() || data.size() % kBlock != 0) return std::nullopt;
    if (mode == AesMode::ECB)
    {
        auto out = data;
        cryptEcb(out.data(), out.size(), false);
        return out;
    }
    if (mode != AesMode::CBC || iv.size() != kBlock) return std::nullopt;
    auto out = data;
    cryptCbc(out.data(), out.size(), iv.data(), false);
    if (!pkcs7Unpad(out)) return std::nullopt;
    return out;
}

Bytes Aes::encrypt(const Bytes& data, AesMode mode, const Bytes& iv) const
{
    return encryptChecked(data, mode, iv).value_or(Bytes{});
}

Bytes Aes::decrypt(const Bytes& data, AesMode mode, const Bytes& iv) const
{
    return decryptChecked(data, mode, iv).value_or(Bytes{});
}

Bytes Aes::ecbEncrypt(const Bytes& data) const { return encrypt(data, AesMode::ECB); }
Bytes Aes::ecbDecrypt(const Bytes& data) const { return decrypt(data, AesMode::ECB); }
Bytes Aes::cbcEncrypt(const Bytes& data, const Bytes& iv) const { return encrypt(data, AesMode::CBC, iv); }
Bytes Aes::cbcDecrypt(const Bytes& data, const Bytes& iv) const { return decrypt(data, AesMode::CBC, iv); }
Bytes Aes::ctrXcrypt(const Bytes& data, const Bytes& iv) const { return encrypt(data, AesMode::CTR, iv); }

} // namespace Crypto
} // namespace LSX_LIB
