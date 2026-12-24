/**
 * @file test_crypto.cpp
 * @brief Crypto 模块深度测试：AES 标准向量 / 三密钥长度 / 摘要 / HMAC / 编码
 */
#include "../tests/test_framework.h"

#include <string>
#include <utility>
#include <vector>

#include "Crypto/Aes.h"
#include "Crypto/Hash.h"
#include "Crypto/Random.h"
#include "Crypto/Aead.h"

using namespace LSX_LIB::Crypto;

static std::vector<std::uint8_t> V(std::initializer_list<std::uint8_t> l)
{
    return std::vector<std::uint8_t>(l);
}

// ---------- AES ----------

LSX_TEST(Aes, InvalidKeyLengthRejected) {
    Aes bad(std::vector<std::uint8_t>(15, 1));
    LSX_EXPECT_TRUE(!bad.valid());
    LSX_EXPECT_TRUE(bad.ecbEncrypt(V({0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15})).empty());
}

LSX_TEST(Aes, EcbStandardVectorAes128) {
    // FIPS 197 附录 C.1：key 000102...0f, plaintext 00112233445566778899aabbccddeeff
    // 密文 69c4e0d86a7b0430d8cdb78070b4c55a
    std::vector<std::uint8_t> key(16), plain(16), expect(16);
    for (int i = 0; i < 16; ++i) { key[i] = i; plain[i] = i * 0x11; }
    std::uint8_t exp[16] = {0x69,0xc4,0xe0,0xd8,0x6a,0x7b,0x04,0x30,
                            0xd8,0xcd,0xb7,0x80,0x70,0xb4,0xc5,0x5a};
    Aes aes(key);
    auto cipher = aes.ecbEncrypt(plain);
    LSX_EXPECT_EQ(cipher.size(), 16u);
    for (int i = 0; i < 16; ++i) LSX_EXPECT_EQ(cipher[i], exp[i]);
    auto back = aes.ecbDecrypt(cipher);
    LSX_EXPECT_EQ(back, plain);
}

LSX_TEST(Aes, EcbStandardVectorAes192) {
    // FIPS 197 附录 C.2：密文 dda97ca4864cdfe06eaf70a0ec0d7191
    std::vector<std::uint8_t> key(24), plain(16);
    for (int i = 0; i < 24; ++i) key[i] = i;
    for (int i = 0; i < 16; ++i) plain[i] = i * 0x11;
    std::uint8_t exp[16] = {0xdd,0xa9,0x7c,0xa4,0x86,0x4c,0xdf,0xe0,
                            0x6e,0xaf,0x70,0xa0,0xec,0x0d,0x71,0x91};
    Aes aes(key);
    auto cipher = aes.ecbEncrypt(plain);
    LSX_EXPECT_EQ(cipher.size(), 16u);
    for (int i = 0; i < 16; ++i) LSX_EXPECT_EQ(cipher[i], exp[i]);
    LSX_EXPECT_EQ(aes.ecbDecrypt(cipher), plain);
}

LSX_TEST(Aes, EcbStandardVectorAes256) {
    // FIPS 197 附录 C.3：密文 8ea2b7ca516745bfeafc49904b496089
    std::vector<std::uint8_t> key(32), plain(16);
    for (int i = 0; i < 32; ++i) key[i] = i;
    for (int i = 0; i < 16; ++i) plain[i] = i * 0x11;
    std::uint8_t exp[16] = {0x8e,0xa2,0xb7,0xca,0x51,0x67,0x45,0xbf,
                            0xea,0xfc,0x49,0x90,0x4b,0x49,0x60,0x89};
    Aes aes(key);
    auto cipher = aes.ecbEncrypt(plain);
    LSX_EXPECT_EQ(cipher.size(), 16u);
    for (int i = 0; i < 16; ++i) LSX_EXPECT_EQ(cipher[i], exp[i]);
    auto back = aes.ecbDecrypt(cipher);
    LSX_EXPECT_EQ(back, plain);
}

LSX_TEST(Aes, CbcRoundtripAllKeySizes) {
    for (std::size_t klen : {16u, 24u, 32u})
    {
        std::vector<std::uint8_t> key(klen), iv(16), plain;
        for (std::size_t i = 0; i < klen; ++i) key[i] = static_cast<std::uint8_t>(i * 3 + 1);
        for (int i = 0; i < 16; ++i) iv[i] = static_cast<std::uint8_t>(0xF0 - i);
        plain = std::vector<std::uint8_t>(37);   // 非整块，触发 PKCS#7
        for (std::size_t i = 0; i < plain.size(); ++i) plain[i] = static_cast<std::uint8_t>(i);
        Aes aes(key);
        auto cipher = aes.encrypt(plain, AesMode::CBC, iv);
        LSX_EXPECT_TRUE(!cipher.empty());
        LSX_EXPECT_EQ(cipher.size() % 16u, 0u);
        auto back = aes.decrypt(cipher, AesMode::CBC, iv);
        LSX_EXPECT_TRUE(back == plain);
    }
}

LSX_TEST(Aes, CbcStandardVectorNist80038a) {
    // NIST SP 800-38A F.2.1 CBC-AES128 首块
    std::uint8_t key_b[16] = {0x2b,0x7e,0x15,0x16,0x28,0xae,0xd2,0xa6,
                              0xab,0xf7,0x15,0x88,0x09,0xcf,0x4f,0x3c};
    std::uint8_t iv_b[16] = {0x00,0x01,0x02,0x03,0x04,0x05,0x06,0x07,
                             0x08,0x09,0x0a,0x0b,0x0c,0x0d,0x0e,0x0f};
    std::uint8_t pt[16] = {0x6b,0xc1,0xbe,0xe2,0x2e,0x40,0x9f,0x96,
                           0xe9,0x3d,0x7e,0x11,0x73,0x93,0x17,0x2a};
    std::uint8_t exp[16] = {0x76,0x49,0xab,0xac,0x81,0x19,0xb2,0x46,
                            0xce,0xe9,0x8e,0x9b,0x12,0xe9,0x19,0x7d};
    Aes aes(std::vector<std::uint8_t>(key_b, key_b + 16));
    std::vector<std::uint8_t> iv(iv_b, iv_b + 16);
    // 直接对单块做 CBC（无填充）需走 IV 初始化路径：用 ecb 无法表达，
    // 这里验证 cbcEncrypt 的填充结果首块与标准向量一致
    auto out = aes.cbcEncrypt(std::vector<std::uint8_t>(pt, pt + 16), iv);
    LSX_EXPECT_TRUE(out.size() >= 16u);
    for (int i = 0; i < 16; ++i) LSX_EXPECT_EQ(out[i], exp[i]);
}

LSX_TEST(Aes, CtrRoundtrip) {
    std::vector<std::uint8_t> key(16, 0x42), iv(16, 0x01);
    std::vector<std::uint8_t> plain(53);   // 任意长度，CTR 无需填充
    for (std::size_t i = 0; i < plain.size(); ++i) plain[i] = static_cast<std::uint8_t>(i);
    Aes aes(key);
    auto c = aes.ctrXcrypt(plain, iv);
    LSX_EXPECT_EQ(c.size(), plain.size());
    LSX_EXPECT_TRUE(c != plain);
    auto back = aes.ctrXcrypt(c, iv);      // CTR 加解密同一函数
    LSX_EXPECT_TRUE(back == plain);
}

LSX_TEST(Aes, BadIvRejected) {
    Aes aes(std::vector<std::uint8_t>(16, 1));
    LSX_EXPECT_TRUE(aes.cbcEncrypt(V({1,2,3}), V({1,2,3})).empty());  // IV 非 16 字节
    LSX_EXPECT_TRUE(aes.ctrXcrypt(V({1,2,3}), V({1,2,3})).empty());
}

LSX_TEST(Aes, Pkcs7PadUnpad) {
    auto padded = pkcs7Pad(V({1,2,3,4,5}));
    LSX_EXPECT_EQ(padded.size(), 16u);
    LSX_EXPECT_EQ(padded.back(), std::uint8_t(11));
    LSX_EXPECT_TRUE(pkcs7Unpad(padded));
    LSX_EXPECT_EQ(padded.size(), 5u);
    // 坏填充
    auto bad = V({1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,9});
    LSX_EXPECT_TRUE(!pkcs7Unpad(bad));
}

LSX_TEST(Aes, TamperedCbcDetectedByPadding) {
    std::vector<std::uint8_t> key(16, 7), iv(16, 3);
    std::vector<std::uint8_t> plain(30, 0xAB);
    Aes aes(key);
    auto c = aes.cbcEncrypt(plain, iv);
    LSX_EXPECT_EQ(c.size(), 32u);
    c[c.size() - 1] ^= 0xFF;               // 篡改最后一个密文块
    auto back = aes.cbcDecrypt(c, iv);
    LSX_EXPECT_TRUE(back.empty());          // 填充校验失败 → 返回空
}

// ---------- SHA-256 ----------

LSX_TEST(Hash, Sha256StandardVectors) {
    LSX_EXPECT_EQ(sha256Hex(""), std::string("e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"));
    LSX_EXPECT_EQ(sha256Hex("abc"), std::string("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
}

LSX_TEST(Hash, Sha256LongInput) {
    // 100 万个 'a' → 标准值 cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0
    std::string s(1000000, 'a');
    LSX_EXPECT_EQ(sha256Hex(s), std::string("cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0"));
}

LSX_TEST(Hash, HmacRfc4231Vector) {
    // RFC 4231 test case 2: key="Jefe", data="what do ya want for nothing?"
    LSX_EXPECT_EQ(hmacSha256Hex("Jefe", "what do ya want for nothing?"),
                  std::string("5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843"));
}

LSX_TEST(Hash, HmacKeyLongerThanBlock) {
    // 独立参考值：Python hmac.digest(b'k' * 100, b'data', 'sha256').hex()
    LSX_EXPECT_EQ(hmacSha256Hex(std::string(100, 'k'), "data"),
                  "09380ee4b802da2363bc96e8e0d133ba275458ea8ddbc564f986fc12b31f8cb1");
}

// ---------- Base64 / Hex ----------

LSX_TEST(Hash, Base64StandardVectors) {
    LSX_EXPECT_EQ(base64Encode(""), std::string(""));
    LSX_EXPECT_EQ(base64Encode("f"), std::string("Zg=="));
    LSX_EXPECT_EQ(base64Encode("fo"), std::string("Zm8="));
    LSX_EXPECT_EQ(base64Encode("foo"), std::string("Zm9v"));
    LSX_EXPECT_EQ(base64Encode("hello"), std::string("aGVsbG8="));
}

LSX_TEST(Hash, Base64RoundtripBinary) {
    std::vector<std::uint8_t> raw(256);
    for (int i = 0; i < 256; ++i) raw[i] = static_cast<std::uint8_t>(i);
    auto enc = base64Encode(raw.data(), raw.size());
    auto dec = base64Decode(enc);
    LSX_EXPECT_TRUE(dec == raw);
}

LSX_TEST(Hash, Base64RejectsInvalid) {
    LSX_EXPECT_TRUE(base64Decode("abc").empty());      // 长度非 4 倍数
    LSX_EXPECT_TRUE(base64Decode("Zm9v!").empty());    // 非法字符
    LSX_EXPECT_TRUE(base64Decode("Z===").empty());     // 非法 padding
}

LSX_TEST(Hash, HexRoundtrip) {
    std::vector<std::uint8_t> raw = {0x00, 0x0F, 0xAB, 0xFF, 0x10};
    auto enc = hexEncode(raw);
    LSX_EXPECT_EQ(enc, std::string("000fabff10"));
    auto dec = hexDecode(enc);
    LSX_EXPECT_TRUE(dec == raw);
    LSX_EXPECT_TRUE(hexDecode("0A0bFF").size() == 3u);   // 大小写混合
    LSX_EXPECT_TRUE(hexDecode("abc").empty());             // 奇数长度
    LSX_EXPECT_TRUE(hexDecode("zz").empty());              // 非法字符
}

LSX_TEST(Hash, ConstantTimeEquals) {
    LSX_EXPECT_TRUE(constantTimeEquals(reinterpret_cast<const std::uint8_t*>("abc"), 3,
                                      reinterpret_cast<const std::uint8_t*>("abc"), 3));
    LSX_EXPECT_TRUE(!constantTimeEquals(reinterpret_cast<const std::uint8_t*>("abc"), 3,
                                       reinterpret_cast<const std::uint8_t*>("abd"), 3));
    LSX_EXPECT_TRUE(!constantTimeEquals(reinterpret_cast<const std::uint8_t*>("abc"), 3,
                                       reinterpret_cast<const std::uint8_t*>("ab"), 2));
}

LSX_TEST(Aes, CtrStandardVectorAndPartialBlock) {
    // NIST SP 800-38A F.5.1：跨越计数器进位的前两块，第二块只取前 5 个字节。
    const Aes aes(hexDecode("2b7e151628aed2a6abf7158809cf4f3c"));
    const auto counter = hexDecode("f0f1f2f3f4f5f6f7f8f9fafbfcfdfeff");
    const auto input = hexDecode("6bc1bee22e409f96e93d7e117393172aae2d8a571e");
    const auto expected = hexDecode("874d6191b620e3261bef6864990db6ce9806f66b79");
    LSX_EXPECT_EQ(expected.size(), 21u);
    LSX_EXPECT_EQ(aes.encrypt(input, AesMode::CTR, counter), expected);
    LSX_EXPECT_EQ(aes.decrypt(expected, AesMode::CTR, counter), input);
}

LSX_TEST(Aes, StringKeysAndDispatchAllModes) {
    const std::vector<std::uint8_t> plain(32, 0x5A);
    for (std::size_t n : {16u, 24u, 32u}) {
        std::string key(n, 'a');
        key[2] = '\0';
        const Aes aes(key);
        LSX_EXPECT_TRUE(aes.valid());
        const auto ecb = aes.encrypt(plain, AesMode::ECB);
        LSX_EXPECT_EQ(aes.decrypt(ecb, AesMode::ECB), plain);
        const std::vector<std::uint8_t> iv(16, 0x5B);
        const auto cbc = aes.encrypt(plain, AesMode::CBC, iv);
        LSX_EXPECT_EQ(cbc.size(), 48u);
        LSX_EXPECT_EQ(aes.decrypt(cbc, AesMode::CBC, iv), plain);
        const std::vector<std::uint8_t> counter(16, 0x5C);
        const auto ctr = aes.encrypt(plain, AesMode::CTR, counter);
        LSX_EXPECT_EQ(aes.decrypt(ctr, AesMode::CTR, counter), plain);
        LSX_EXPECT_TRUE(aes.ecbEncrypt({1, 2}).empty() && aes.ecbDecrypt({1}).empty());
    }
}

LSX_TEST(Aes, PaddingFullBlockAndInvalidBlockSizes) {
    const std::vector<std::uint8_t> input(8, 0xAA);
    auto padded = pkcs7Pad(input, 8);
    LSX_EXPECT_EQ(padded.size(), 16u);
    LSX_EXPECT_EQ(padded.back(), 8);
    LSX_EXPECT_TRUE(pkcs7Unpad(padded, 8));
    LSX_EXPECT_EQ(padded, input);
    for (auto block : {0u, 256u}) {
        LSX_EXPECT_TRUE(pkcs7Pad(input, block).empty());
        LSX_EXPECT_TRUE(!pkcs7Unpad(padded, block));
        LSX_EXPECT_EQ(padded, input);
    }
}

LSX_TEST(Hash, EmbeddedZerosInMessageAndKey) {
    const std::string key("k\0x", 3), text("a\0b", 3);
    const std::vector<std::uint8_t> data(text.begin(), text.end());
    const auto hash = sha256(data);
    const auto mac = hmacSha256(key, text);
    LSX_EXPECT_EQ(sha256(text), hash);
    LSX_EXPECT_EQ(hexEncode(hash.data(), hash.size()),
                  "59b271ae1bbcb1d31d41929817f4b16fb439eb4f31520b5ad1d5ce98920a7138");
    LSX_EXPECT_EQ(hexEncode(mac.data(), mac.size()),
                  "28db1d163e7cafc27bc037eed42a34abe45dc14ea7b3ca7e21f43eeb4cf158f4");
}

LSX_TEST(Aes, MoveCopyAndReassignment) {
    const auto key = hexDecode("000102030405060708090a0b0c0d0e0f");
    const auto pt = hexDecode("00112233445566778899aabbccddeeff");
    const auto ct = hexDecode("69c4e0d86a7b0430d8cdb78070b4c55a");
    Aes original(key);
    const auto copy = original;
    Aes moved(std::move(original));
    LSX_EXPECT_TRUE(!original.valid() && moved.valid() && copy.valid());
    LSX_EXPECT_EQ(moved.ecbEncrypt(pt), ct);
    original = std::move(moved);
    LSX_EXPECT_TRUE(!moved.valid() && original.valid());
    LSX_EXPECT_EQ(original.ecbEncrypt(pt), ct);
    moved = copy;
    LSX_EXPECT_EQ(moved.ecbEncrypt(pt), ct);
}

LSX_TEST(Aes, CheckedEmptyMessage) {
    const Aes aes(std::string(16, 'k'));
    const std::vector<std::uint8_t> iv(16, 1);
    const auto cipher = aes.encryptChecked({}, AesMode::CBC, iv);
    LSX_EXPECT_TRUE(cipher && cipher->size() == 16);
    const auto empty = aes.decryptChecked(*cipher, AesMode::CBC, iv);
    LSX_EXPECT_TRUE(empty && empty->empty());
    const auto counter = aes.encryptChecked({}, AesMode::CTR, iv);
    LSX_EXPECT_TRUE(counter && counter->empty());
    LSX_EXPECT_TRUE(!aes.encryptChecked({}, AesMode::CBC));
}

LSX_TEST(Aes, IndependentCbcAndCtrTwoBlocksAllKeys) {
    // SP 800-38A 前两块；CBC 还包括第三块 PKCS#7。参考值用 OpenSSL enc 独立核对。
    const auto input = hexDecode("6bc1bee22e409f96e93d7e117393172aae2d8a571e03ac9c9eb76fac45af8e51");
    const auto iv = hexDecode("000102030405060708090a0b0c0d0e0f");
    const auto counter = hexDecode("f0f1f2f3f4f5f6f7f8f9fafbfcfdfeff");
    struct Vector { const char* key; const char* cbc; const char* ctr; };
    const Vector vectors[] = {
        {"2b7e151628aed2a6abf7158809cf4f3c",
         "7649abac8119b246cee98e9b12e9197d5086cb9b507219ee95db113a917678b255e21d7100b988ffec32feeafaf23538",
         "874d6191b620e3261bef6864990db6ce9806f66b7970fdff8617187bb9fffdff"},
        {"8e73b0f7da0e6452c810f32b809079e562f8ead2522c6b7b",
         "4f021db243bc633d7178183a9fa071e8b4d9ada9ad7dedf4e5e738763f69145ac81ca99c3a1e883fa8d834316a2275ec",
         "1abc932417521ca24f2b0459fe7e6e0b090339ec0aa6faefd5ccc2c6f4ce8e94"},
        {"603deb1015ca71be2b73aef0857d77811f352c073b6108d72d9810a30914dff4",
         "f58c4c04d6e5f1ba779eabfb5f7bfbd69cfc4e967edb808d679f777bc6702c7d3a3aa5e0213db1a9901f9036cf5102d2",
         "601ec313775789a5b7a7f504bbf3d228f443e3ca4d62b59aca84e990cacaf5c5"}
    };
    for (const auto& v : vectors) {
        const Aes aes(hexDecode(v.key));
        const auto cbc = hexDecode(v.cbc), ctr = hexDecode(v.ctr);
        LSX_EXPECT_EQ(aes.cbcEncrypt(input, iv), cbc);
        LSX_EXPECT_EQ(aes.cbcDecrypt(cbc, iv), input);
        LSX_EXPECT_EQ(aes.ctrXcrypt(input, counter), ctr);
        LSX_EXPECT_EQ(aes.ctrXcrypt(ctr, counter), input);
    }
}

LSX_TEST(Hash, CheckedEncodingsAndLineFolding) {
    const auto empty = base64DecodeChecked("");
    const auto hex = hexDecodeChecked("");
    LSX_EXPECT_TRUE(empty && empty->empty() && hex && hex->empty());
    const auto folded = base64DecodeChecked("SGVs\nbG8=\t");
    LSX_EXPECT_TRUE(folded && *folded == V({'H','e','l','l','o'}));
    LSX_EXPECT_TRUE(!base64DecodeChecked("SGVs\nbG8=", Base64Policy::Canonical));
    for (const std::string& plain : {std::string("f"),std::string("fo"),std::string("foo")}) {
        const auto decoded = base64DecodeChecked(base64Encode(plain), Base64Policy::Canonical);
        LSX_EXPECT_TRUE(decoded && std::string(decoded->begin(), decoded->end()) == plain);
    }
}

LSX_TEST(Aes, Pkcs7UnpadConstantTimeAllSizesAndErrors) {
    for (std::size_t pad = 1; pad <= 16; ++pad) {
        std::vector<std::uint8_t> input(16 - pad, 0x33);
        auto padded = pkcs7Pad(input, 16);
        LSX_EXPECT_EQ(padded.size(), 16u);
        LSX_EXPECT_EQ(padded.back(), static_cast<std::uint8_t>(pad));
        LSX_EXPECT_TRUE(pkcs7Unpad(padded, 16));
        LSX_EXPECT_EQ(padded, input);
    }
    std::vector<std::uint8_t> badZero(16, 0x00);
    LSX_EXPECT_TRUE(!pkcs7Unpad(badZero, 16));
    std::vector<std::uint8_t> badHigh(16, 17);
    LSX_EXPECT_TRUE(!pkcs7Unpad(badHigh, 16));
    std::vector<std::uint8_t> badBody(16, 0x04);
    badBody[13] = 0x05;
    LSX_EXPECT_TRUE(!pkcs7Unpad(badBody, 16));
}

LSX_TEST(Hash, StreamingSha256AndReuse) {
    Sha256 hasher;
    LSX_EXPECT_EQ(hexEncode(hasher.finish().data(), 32),
                  "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    hasher.update(std::string("abc"));
    LSX_EXPECT_EQ(hexEncode(hasher.finish().data(), 32),
                  "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");

    std::vector<std::uint8_t> big(2000);
    for (std::size_t i = 0; i < big.size(); ++i) big[i] = static_cast<std::uint8_t>(i * 31 + 7);
    const auto expected = sha256(big);
    for (std::size_t chunk : {1u, 63u, 64u, 65u}) {
        for (std::size_t off = 0; off < big.size(); off += chunk) {
            hasher.update(big.data() + off, std::min(chunk, big.size() - off));
        }
        LSX_EXPECT_EQ(hasher.finish(), expected);
    }
}

LSX_TEST(Hash, NullPointersAndRandomBytes) {
    const std::uint8_t sample[] = {1, 2, 3};
    auto expectInvalid = [](auto fn) {
        bool caught = false;
        try { fn(); } catch (const std::invalid_argument&) { caught = true; }
        LSX_EXPECT_TRUE(caught);
    };
    expectInvalid([] { (void)sha256(nullptr, 1); });
    expectInvalid([] { (void)sha256Hex(nullptr, 1); });
    expectInvalid([] { (void)hmacSha256(nullptr, 1, nullptr, 0); });
    expectInvalid([&] { (void)hmacSha256(sample, 3, nullptr, 1); });
    expectInvalid([] { (void)base64Encode(nullptr, 1); });
    expectInvalid([] { (void)hexEncode(nullptr, 1); });
    expectInvalid([] { Sha256 h; h.update(nullptr, 1); });
    LSX_EXPECT_TRUE(!constantTimeEquals(nullptr, 3, sample, 3));
    LSX_EXPECT_TRUE(!constantTimeEquals(sample, 3, nullptr, 3));
    LSX_EXPECT_TRUE(constantTimeEquals(nullptr, 0, nullptr, 0));

    LSX_EXPECT_TRUE(randomBytes(0).empty());
    const auto r1 = randomBytes(64);
    const auto r2 = randomBytes(64);
    LSX_EXPECT_EQ(r1.size(), 64u);
    LSX_EXPECT_EQ(r2.size(), 64u);
    LSX_EXPECT_TRUE(r1 != r2);
}

LSX_TEST(Aead, ChaCha20Poly1305Rfc8439VectorAndTamper) {
    // RFC 8439 §2.8.2 test vector
    const auto key = hexDecode("808182838485868788898a8b8c8d8e8f909192939495969798999a9b9c9d9e9f");
    const auto nonce = hexDecode("070000004041424344454647");
    const auto aad = hexDecode("50515253c0c1c2c3c4c5c6c7");
    const std::string ptStr =
        "Ladies and Gentlemen of the class of '99: If I could offer you only one tip for the future, sunscreen would be it.";
    const std::vector<std::uint8_t> pt(ptStr.begin(), ptStr.end());
    const auto expectedCt = hexDecode(
        "d31a8d34648e60db7b86afbc53ef7ec2a4aded51296e08fea9e2b5a736ee62d6"
        "3dbea45e8ca9671282fafb69da92728b1a71de0a9e060b2905d6a5b67ecd3b36"
        "92ddbd7f2d778b8c9803aee328091b58fab324e4fad675945585808b4831d7bc"
        "3ff4def08e4b7a9de576d26586cec64b6116");
    const auto expectedTag = hexDecode("1ae10b594f09e26a7e902ecbd0600691");

    std::vector<std::uint8_t> ct;
    std::array<std::uint8_t, kPoly1305TagSize> tag{};
    LSX_EXPECT_TRUE(chacha20Poly1305Encrypt(key, nonce, aad, pt, ct, tag));
    LSX_EXPECT_EQ(ct, expectedCt);
    LSX_EXPECT_EQ(std::vector<std::uint8_t>(tag.begin(), tag.end()), expectedTag);

    std::vector<std::uint8_t> dec;
    LSX_EXPECT_TRUE(chacha20Poly1305Decrypt(key, nonce, aad, ct, tag, dec));
    LSX_EXPECT_EQ(dec, pt);

    // Tamper AAD / ciphertext / tag -> rejected and plaintext cleared
    auto badAad = aad; badAad[0] ^= 0x01;
    LSX_EXPECT_TRUE(!chacha20Poly1305Decrypt(key, nonce, badAad, ct, tag, dec));
    LSX_EXPECT_TRUE(dec.empty());
    auto badCt = ct; badCt[10] ^= 0x80;
    LSX_EXPECT_TRUE(!chacha20Poly1305Decrypt(key, nonce, aad, badCt, tag, dec));
    LSX_EXPECT_TRUE(dec.empty());
    auto badTag = tag; badTag[15] ^= 0x01;
    LSX_EXPECT_TRUE(!chacha20Poly1305Decrypt(key, nonce, aad, ct, badTag, dec));
    LSX_EXPECT_TRUE(dec.empty());

    // In-place seal/open
    std::vector<std::uint8_t> inplace = pt;
    std::array<std::uint8_t, kPoly1305TagSize> itag{};
    LSX_EXPECT_TRUE(chacha20Poly1305Seal(key.data(), nonce.data(), aad.data(), aad.size(),
                                          inplace.data(), inplace.size(), inplace.data(), itag.data()));
    LSX_EXPECT_EQ(inplace, expectedCt);
    LSX_EXPECT_TRUE(chacha20Poly1305Open(key.data(), nonce.data(), aad.data(), aad.size(),
                                          inplace.data(), inplace.size(), itag.data(), inplace.data()));
    LSX_EXPECT_EQ(inplace, pt);

    // Empty plaintext & AAD + bad lengths
    std::array<std::uint8_t, kPoly1305TagSize> etag{};
    LSX_EXPECT_TRUE(chacha20Poly1305Seal(key.data(), nonce.data(), nullptr, 0, nullptr, 0, nullptr, etag.data()));
    LSX_EXPECT_TRUE(chacha20Poly1305Open(key.data(), nonce.data(), nullptr, 0, nullptr, 0, etag.data(), nullptr));
    std::vector<std::uint8_t> shortKey(16, 0);
    LSX_EXPECT_TRUE(!chacha20Poly1305Encrypt(shortKey, nonce, aad, pt, ct, tag));
}
