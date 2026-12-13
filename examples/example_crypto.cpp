/**
 * @file example_crypto.cpp
 * @brief LIBLSX Crypto 模块使用示例
 *
 * 演示内容：
 *   1. AES 加解密（CBC，自动 PKCS#7 填充）
 *   2. SHA-256 摘要与 HMAC-SHA256
 *   3. Base64 / Hex 编解码
 *   4. 常量时间比较
 *
 * 关键点：
 *   - AES key 长度决定档位：16/24/32 字节 -> AES-128/192/256，非法长度 valid()==false。
 *   - CBC 自动 PKCS#7 填充（输入任意长度）；ECB 要求 16 倍数且不做填充。
 *   - 下方固定密钥、IV 和计数器仅是测试向量。实际 CBC 需不可预测的随机 IV；
 *     CTR 在同一密钥下不可重复使用计数器块。三种模式本身都不提供消息认证。
 *   - Checked 接口的无值表示校验失败，可区分空消息。容器分配异常仍可能抛出。
 */

#include "example_check.h"

#include "Crypto/lsx_crypto.h"

#include <cstdint>
#include <iostream>
#include <string>
#include <vector>

namespace cr = LSX_LIB::Crypto;

int main() try
{
    std::cout << "===== Crypto 加解密/摘要/编码示例 =====\n";

    // ---- 1) AES-CBC 加解密（自动 PKCS#7 填充）----
    std::vector<std::uint8_t> key(16, 0x2B);   // 16 字节 -> AES-128
    std::vector<std::uint8_t> iv(16, 0x00);    // 固定 IV 只用于可重复的本地验证
    cr::Aes aes(key);
    std::cout << "  AES 有效: " << (aes.valid() ? "是" : "否") << "\n";

    // 明文 5 字节（非 16 倍数，靠 PKCS#7 自动填充）
    std::vector<std::uint8_t> plain{0x68, 0x65, 0x6C, 0x6C, 0x6F};  // "hello"
    auto cipher = aes.encrypt(plain, cr::AesMode::CBC, iv);
    auto back = aes.decrypt(cipher, cr::AesMode::CBC, iv);
    std::cout << "  CBC: 明文 " << plain.size() << " 字节 -> 密文 "
              << cipher.size() << " 字节 -> 还原 " << back.size() << " 字节\n";

    const auto checked = aes.decryptChecked(cipher, cr::AesMode::CBC, iv);
    example::check(checked && *checked == plain, "先检查解密状态，再取消息");
    const auto empty = cr::base64DecodeChecked("", cr::Base64Policy::Canonical);
    example::check(empty && empty->empty(), "空字符串是合法编码");

    // ---- 2) SHA-256 与 HMAC-SHA256（十六进制输出）----
    std::cout << "  sha256(abc)        = " << cr::sha256Hex(std::string("abc")) << "\n";
    std::cout << "  hmac-sha256(key,data) = "
              << cr::hmacSha256Hex("key", "The quick brown fox") << "\n";

    // ---- 3) Base64 / Hex 编解码 ----
    std::string b64 = cr::base64Encode(std::string("hello"));
    auto decoded = cr::base64Decode(b64);
    std::cout << "  base64(hello) = " << b64 << "，解码回 " << decoded.size() << " 字节\n";

    std::string hex = cr::hexEncode(reinterpret_cast<const std::uint8_t*>("AB"), 2);
    std::cout << "  hex(AB) = " << hex << "\n";

    // ---- 4) 常量时间比较（防时序侧信道）----
    std::uint8_t a[] = {1, 2, 3}, b[] = {1, 2, 3}, c[] = {1, 2, 4};
    std::cout << "  常量时间比较: 相同=" << cr::constantTimeEquals(a, 3, b, 3)
              << "，不同=" << cr::constantTimeEquals(a, 3, c, 3) << "\n";

    example::check(aes.valid() && cipher.size() == 16 && back == plain, "CBC 填充和回环");
    const std::vector<std::uint8_t> counter(16, 0x01);
    const auto ctr = aes.encrypt(plain, cr::AesMode::CTR, counter);
    example::check(ctr.size() == plain.size() && aes.decrypt(ctr, cr::AesMode::CTR, counter) == plain,
                   "CTR 无填充回环");
    const std::vector<std::uint8_t> block(16, 0x41);
    example::check(aes.decrypt(aes.encrypt(block, cr::AesMode::ECB), cr::AesMode::ECB) == block,
                   "ECB 单块接口");
    // 也可使用专用模式接口。加解密分离，固定测试向量不用于真实消息。
    example::check(aes.cbcDecrypt(cipher, iv) == plain && aes.ctrXcrypt(ctr, counter) == plain &&
                   aes.ecbDecrypt(aes.ecbEncrypt(block)) == block, "按模式直接调用");
    for (std::size_t n : {16u, 24u, 32u}) {
        const cr::Aes fixture(std::string(n, 'k'));
        example::check(fixture.valid() && fixture.ecbDecrypt(fixture.ecbEncrypt(block)) == block,
                       "AES-128/192/256 字符串密钥（原始字节）");
    }
    auto padded = cr::pkcs7Pad(block);
    example::check(padded.size() == 32 && cr::pkcs7Unpad(padded) && padded == block,
                   "整块原文仍需一整块 PKCS#7 填充");
    example::check(!cr::Aes(std::string("bad")).valid() && aes.ecbEncrypt(plain).empty() &&
                   aes.cbcEncrypt(plain, {}).empty(), "拒绝非法密钥、块长度和 IV");
    example::check(b64 == "aGVsbG8=" && decoded == plain, "Base64 编解码");
    example::check(hex == "4142" && cr::hexDecode(hex) == std::vector<std::uint8_t>{0x41, 0x42},
                   "Hex 编解码");
    example::check(cr::sha256Hex(std::string("abc")) ==
                   "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad", "SHA-256 标准向量");
    example::check(cr::hmacSha256Hex("key", "The quick brown fox") ==
                   "203d1e5cedd2d18f8c5a3beff0bd9c1ebcb97097dfcb288c46b00c9227fde2c0",
                   "HMAC-SHA256 固定向量");
    example::check(cr::constantTimeEquals(a, 3, b, 3) && !cr::constantTimeEquals(a, 3, c, 3),
                   "比较相同和不同字节");
    const auto hash = cr::sha256(plain);
    const auto mac = cr::hmacSha256("key", "hello");
    const auto expectedMac = cr::hexDecode(cr::hmacSha256Hex("key", "hello"));
    example::check(cr::hexEncode(hash.data(), hash.size()) == cr::sha256Hex("hello") &&
                   cr::constantTimeEquals(mac.data(), mac.size(), expectedMac.data(), expectedMac.size()),
                   "二进制摘要、MAC 与十六进制结果一致");
    example::check(cr::base64Decode("abc").empty() && cr::hexDecode("zz").empty(),
                   "拒绝非法编码");
    return 0;
}
catch (const std::exception& error)
{
    return example::fail(error);
}
