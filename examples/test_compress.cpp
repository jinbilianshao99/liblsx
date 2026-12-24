/**
 * @file test_compress.cpp
 * @brief Compress 模块深度测试：DEFLATE/zlib/gzip 回环、RLE、校验和
 */
#include "../tests/test_framework.h"

#include <algorithm>
#include <string>
#include <vector>

#include "Compress/Compress.h"
#include "Checksum/Checksum.h"

using namespace LSX_LIB::Compress;

static std::vector<std::uint8_t> textData(std::size_t n)
{
    const std::string words = "the quick brown fox jumps over the lazy dog ";
    std::vector<std::uint8_t> d;
    d.reserve(n);
    while (d.size() < n)
        for (char c : words) { d.push_back(static_cast<std::uint8_t>(c)); if (d.size() >= n) break; }
    d.resize(n);
    return d;
}

LSX_TEST(Compress, DeflateInflateRoundtrip) {
    auto data = textData(4096);
    auto c = deflate(data);
    LSX_EXPECT_TRUE(!c.empty());
    LSX_EXPECT_TRUE(c.size() < data.size());   // 高重复文本应明显压缩
    auto back = inflate(c, data.size());
    LSX_EXPECT_TRUE(back == data);
}

LSX_TEST(Compress, DeflateEmptyReturnsEmpty) {
    LSX_EXPECT_TRUE(deflate(std::vector<std::uint8_t>{}).empty());
    LSX_EXPECT_TRUE(inflate(std::vector<std::uint8_t>{}).empty());
}

LSX_TEST(Compress, InflateAutoGrowWithoutExpectedSize) {
    auto data = textData(100000);
    auto c = deflate(data);
    auto back = inflate(c);   // expected_size = 0，验证自动扩容
    LSX_EXPECT_TRUE(back == data);
}

LSX_TEST(Compress, LevelAffectsSize) {
    auto data = textData(20000);
    auto c0 = deflate(data, Level::NoCompression);
    auto c9 = deflate(data, Level::Best);
    LSX_EXPECT_TRUE(c0.size() > c9.size());
    LSX_EXPECT_TRUE(inflate(c0, data.size()) == data);
    LSX_EXPECT_TRUE(inflate(c9, data.size()) == data);
}

LSX_TEST(Compress, ZlibRoundtrip) {
    auto data = textData(8192);
    auto c = zlibCompress(data);
    LSX_EXPECT_TRUE(c.size() >= 6u);              // 2 头 + 4 Adler32 尾
    LSX_EXPECT_EQ(c[0], std::uint8_t(0x78));      // CMF：deflate/32K window
    auto back = zlibDecompress(c);
    LSX_EXPECT_TRUE(back == data);
}

LSX_TEST(Compress, ZlibPresetDictionaryStatus) {
    // Python zlib.compressobj() 同一条记录，分别不传字典和传 zdict=b"temperature=;humidity=;ok"。
    const std::string text = "temperature=24.5;humidity=42.7;ok";
    const std::vector<std::uint8_t> ordinary{
        0x78,0x9c,0x2b,0x49,0xcd,0x2d,0x48,0x2d,0x4a,0x2c,0x29,0x2d,0x4a,0xb5,
        0x35,0x32,0xd1,0x33,0xb5,0xce,0x28,0xcd,0xcd,0x4c,0xc9,0x2c,0xa9,0xb4,
        0x35,0x31,0xd2,0x33,0xb7,0xce,0xcf,0x06,0x00,0xce,0x79,0x0b,0x7a
    };
    const std::vector<std::uint8_t> preset{
        0x78,0xbb,0x83,0xdd,0x09,0xe6,0x2b,0x41,0x92,0x30,0x32,0xd1,0x33,0x45,
        0x48,0x9a,0x18,0xe9,0x99,0x03,0x15,0x00,0x00,0xce,0x79,0x0b,0x7a
    };
    const auto plain = decode(Format::Zlib, ordinary);
    LSX_EXPECT_TRUE(plain.ok());
    LSX_EXPECT_EQ(std::string(plain.data.begin(), plain.data.end()), text);
    const auto unsupported = decode(Format::Zlib, preset);
    LSX_EXPECT_EQ(unsupported.status, Status::UnsupportedDictionary);
    LSX_EXPECT_TRUE(unsupported.data.empty());
    LSX_EXPECT_TRUE(zlibDecompress(preset).empty()); // 旧接口仍返回空向量。
}

LSX_TEST(Compress, ZlibRejectsCorrupted) {
    auto c = zlibCompress(textData(100));
    LSX_EXPECT_TRUE(!c.empty());
    c[c.size() / 2] ^= 0xFF;
    LSX_EXPECT_TRUE(zlibDecompress(c).empty());
}

LSX_TEST(Compress, GzipRoundtripAndHeader) {
    auto data = textData(4096);
    auto g = gzipCompress(data);
    LSX_EXPECT_TRUE(g.size() > 18u);
    LSX_EXPECT_EQ(g[0], std::uint8_t(0x1F));
    LSX_EXPECT_EQ(g[1], std::uint8_t(0x8B));
    LSX_EXPECT_EQ(g[2], std::uint8_t(8));
    auto back = gzipDecompress(g);
    LSX_EXPECT_TRUE(back == data);
}

LSX_TEST(Compress, GzipRejectsCorruptedCrc) {
    auto g = gzipCompress(textData(100));
    g[g.size() - 5] ^= 0xFF;    // 篡改 CRC32 尾
    LSX_EXPECT_TRUE(gzipDecompress(g).empty());
}

LSX_TEST(Compress, RleRoundtrip) {
    std::vector<std::uint8_t> data = {1,1,1,1,2,2,3,3,3,3,3,0,0,0,0,0,0,0,0};
    auto c = rleEncode(data);
    LSX_EXPECT_TRUE(c.size() < data.size());   // 重复度高 → 压缩
    auto back = rleDecode(c);
    LSX_EXPECT_TRUE(back == data);
}

LSX_TEST(Compress, RleSingleRunAndEmpty) {
    LSX_EXPECT_TRUE(rleEncode(std::vector<std::uint8_t>{}).empty());
    std::vector<std::uint8_t> single(10, 0x77);
    auto c = rleEncode(single);
    LSX_EXPECT_EQ(c.size(), 2u);
    LSX_EXPECT_TRUE(rleDecode(c) == single);
}

LSX_TEST(Compress, RleLongRunSplitsAt255) {
    std::vector<std::uint8_t> data(600, 0xAB);
    auto c = rleEncode(data);
    LSX_EXPECT_TRUE(c.size() >= 6u);   // 至少 3 个 [value,count] 对
    LSX_EXPECT_TRUE(rleDecode(c) == data);
}

LSX_TEST(Compress, RleRejectsOddAndZeroCount) {
    std::vector<std::uint8_t> odd = {1, 2, 3};
    LSX_EXPECT_TRUE(rleDecode(odd).empty());
    std::vector<std::uint8_t> zero = {1, 0};
    LSX_EXPECT_TRUE(rleDecode(zero).empty());
}

LSX_TEST(Compress, Crc32MatchesChecksumModule) {
    auto d = textData(1000);
    LSX_EXPECT_EQ(crc32(d.data(), d.size()),
                  LSX_LIB::Checksum::Crc32::calc(d.data(), d.size()));
}

LSX_TEST(Compress, Adler32StandardVector) {
    // "Wikipedia" → 0x11E60398（标准示例）
    std::string s = "Wikipedia";
    LSX_EXPECT_EQ(adler32(reinterpret_cast<const std::uint8_t*>(s.data()), s.size()),
                  std::uint32_t(0x11E60398u));
}

LSX_TEST(Compress, IndependentStreamsAndGzipOptionalHeader) {
    // Python zlib 对 "abc" 的独立编码；gzip 头含 EXTRA、文件名、注释、头 CRC。
    // 整个 gzip 向量可用 zlib.decompress(bytes, 31) 复核，不依赖被测编码器。
    const std::vector<std::uint8_t> expected = {'a', 'b', 'c'};
    const std::vector<std::uint8_t> zlib = {
        0x78, 0x9c, 0x4b, 0x4c, 0x4a, 0x06, 0x00, 0x02, 0x4d, 0x01, 0x27
    };
    std::vector<std::uint8_t> gzip = {
        0x1f, 0x8b, 0x08, 0x1e, 0, 0, 0, 0, 0, 3,
        5, 0, 'l', 's', 1, 0, 0, 'x', 0, 'o', 'k', 0, 0x28, 0x9b,
        0x4b, 0x4c, 0x4a, 0x06, 0x00, 0xc2, 0x41, 0x24, 0x35, 3, 0, 0, 0
    };
    LSX_EXPECT_EQ(inflate(zlib.data() + 2, zlib.size() - 6, 1), expected);
    LSX_EXPECT_EQ(zlibDecompress(zlib), expected);
    LSX_EXPECT_EQ(gzipDecompress(gzip), expected);
    gzip[gzip.size() - 4] = 4; // 尾部 ISIZE 必须等于实际长度。
    LSX_EXPECT_TRUE(gzipDecompress(gzip).empty());
}

LSX_TEST(Compress, AllLevelsOnBinaryInput) {
    std::vector<std::uint8_t> input(1024);
    for (std::size_t i = 0; i < input.size(); ++i)
        input[i] = static_cast<std::uint8_t>(i);
    for (auto level : {Level::NoCompression, Level::Fastest, Level::Default, Level::Best}) {
        const auto packed = deflate(input.data(), input.size(), level);
        LSX_EXPECT_EQ(inflate(packed, input.size()), input);
        LSX_EXPECT_EQ(zlibDecompress(zlibCompress(input, level)), input);
        LSX_EXPECT_EQ(gzipDecompress(gzipCompress(input, level)), input);
    }
    LSX_EXPECT_EQ(rleDecode(rleEncode(input.data(), input.size())), input);
}

LSX_TEST(Compress, GzipMembersSharePlainBudget) {
    const std::vector<std::uint8_t> a{'a','p','p','l','e'}, b{'p','e','a','c','h'};
    std::vector<std::uint8_t> file, expected;
    const std::vector<std::uint8_t> empty;
    for (const auto& part : {empty, a, a, empty, b, empty}) {
        auto member = encode(Format::Gzip, part);
        LSX_EXPECT_TRUE(member.ok() && !member.data.empty());
        file.insert(file.end(), member.data.begin(), member.data.end());
        expected.insert(expected.end(), part.begin(), part.end());
    }
    const auto full = decode(Format::Gzip, file, expected.size());
    LSX_EXPECT_TRUE(full.ok());
    LSX_EXPECT_EQ(full.data, expected);
    LSX_EXPECT_EQ(gzipDecompress(file), expected);
    const auto limited = decode(Format::Gzip, file, expected.size() - 1);
    LSX_EXPECT_EQ(limited.status, Status::LimitExceeded);
    LSX_EXPECT_TRUE(limited.data.empty());
}

LSX_TEST(Compress, CheckedEmptyAndPlainLimits) {
    for (auto format : {Format::RawDeflate, Format::Zlib, Format::Gzip, Format::Rle}) {
        const auto packed = encode(format, {}, 0);
        LSX_EXPECT_TRUE(packed.ok());
        const auto decoded = decode(format, packed.data, 0);
        LSX_EXPECT_TRUE(decoded.ok() && decoded.data.empty());
        const auto input = textData(4096);
        LSX_EXPECT_EQ(encode(format, input, 4095).status, Status::LimitExceeded);
        const auto encoded = encode(format, input, 4096);
        LSX_EXPECT_TRUE(encoded.ok());
        LSX_EXPECT_EQ(decode(format, encoded.data, 4095).status, Status::LimitExceeded);
        for (auto limit : {4096u, 4097u}) {
            const auto out = decode(format, encoded.data, limit);
            LSX_EXPECT_TRUE(out.ok() && out.data == input);
        }
    }
}

LSX_TEST(Compress, RleCallerBuffers) {
    const std::uint8_t input[]{1,1,1,2,2};
    std::uint8_t packed[4], plain[5];
    const auto result = rleEncodeTo(input, sizeof(input), packed, sizeof(packed));
    LSX_EXPECT_TRUE(result.ok() && result.written == sizeof(packed));
    const auto back = rleDecodeTo(packed, result.written, plain, sizeof(plain));
    LSX_EXPECT_TRUE(back.ok() && back.written == sizeof(input));
    LSX_EXPECT_TRUE(std::equal(input, input + sizeof(input), plain));
    LSX_EXPECT_EQ(rleDecodeTo(packed, sizeof(packed), plain, 4).status, Status::BufferTooSmall);
    LSX_EXPECT_EQ(rleEncodeTo(input, sizeof(input), packed, 3).status, Status::BufferTooSmall);
    LSX_EXPECT_TRUE(rleEncodeTo(nullptr, 0, nullptr, 0).ok());
}

LSX_TEST(Compress, RleCallerBufferPlainLimit) {
    // 两种长度的输出区都足够，失败不能是空间不足。解码时复用原文区以降低内存占用。
    std::vector<std::uint8_t> plain(MaxPlainSize + 1, 0x5a);
    std::vector<std::uint8_t> packed(2 * ((plain.size() + 254) / 255));
    const auto over = rleEncodeTo(plain.data(), plain.size(), packed.data(), packed.size());
    LSX_EXPECT_EQ(over.status, Status::LimitExceeded);
    LSX_EXPECT_EQ(over.written, 0u);
    LSX_EXPECT_TRUE(std::all_of(packed.begin(), packed.end(), [](auto v) { return v == 0; }));
    const auto exact = rleEncodeTo(plain.data(), MaxPlainSize, packed.data(), packed.size());
    LSX_EXPECT_TRUE(exact.ok());
    std::fill(plain.begin(), plain.end(), 0);
    const auto back = rleDecodeTo(packed.data(), exact.written, plain.data(), MaxPlainSize);
    LSX_EXPECT_TRUE(back.ok() && back.written == MaxPlainSize);
    LSX_EXPECT_TRUE(std::all_of(plain.begin(), plain.end() - 1, [](auto v) { return v == 0x5a; }));
    LSX_EXPECT_EQ(plain.back(), 0u);
}

LSX_TEST(Compress, DecodeToSingleStreamAndEdgeCases) {
    const auto input = textData(4096);
    for (auto fmt : {Format::RawDeflate, Format::Zlib, Format::Gzip, Format::Rle}) {
        const auto encoded = encode(fmt, input);
        LSX_EXPECT_TRUE(encoded.ok());

        std::vector<std::uint8_t> exact(input.size());
        const auto rExact = decodeTo(fmt, encoded.data.data(), encoded.data.size(), exact.data(), exact.size());
        LSX_EXPECT_TRUE(rExact.ok() && rExact.written == input.size());
        LSX_EXPECT_EQ(exact, input);

        std::vector<std::uint8_t> larger(input.size() + 1, 0xCC);
        const auto rLarger = decodeTo(fmt, encoded.data.data(), encoded.data.size(), larger.data(), larger.size());
        LSX_EXPECT_TRUE(rLarger.ok() && rLarger.written == input.size());
        LSX_EXPECT_TRUE(std::equal(input.begin(), input.end(), larger.begin()));

        std::vector<std::uint8_t> smaller(input.size() - 1);
        const auto rSmall = decodeTo(fmt, encoded.data.data(), encoded.data.size(), smaller.data(), smaller.size());
        LSX_EXPECT_EQ(rSmall.status, Status::BufferTooSmall);

        auto trailing = encoded.data;
        trailing.push_back(0x00);
        LSX_EXPECT_EQ(decodeTo(fmt, trailing.data(), trailing.size(), exact.data(), exact.size()).status,
                      Status::InvalidData);
    }

    // Two concatenated gzip members must be rejected by single-stream decodeTo.
    const auto gz = encode(Format::Gzip, input);
    LSX_EXPECT_TRUE(gz.ok());
    auto twoMembers = gz.data;
    twoMembers.insert(twoMembers.end(), gz.data.begin(), gz.data.end());
    std::vector<std::uint8_t> out(input.size() * 2);
    LSX_EXPECT_EQ(decodeTo(Format::Gzip, twoMembers.data(), twoMembers.size(), out.data(), out.size()).status,
                  Status::InvalidData);

    // Corrupted gzip CRC must be rejected.
    auto badCrc = gz.data;
    badCrc[badCrc.size() - 8] ^= 0x01;
    LSX_EXPECT_EQ(decodeTo(Format::Gzip, badCrc.data(), badCrc.size(), out.data(), out.size()).status,
                  Status::InvalidData);

    // Empty plaintext round-trip.
    for (auto fmt : {Format::RawDeflate, Format::Zlib, Format::Gzip}) {
        const auto encEmpty = encode(fmt, {});
        LSX_EXPECT_TRUE(encEmpty.ok());
        const auto rEmpty = decodeTo(fmt, encEmpty.data.data(), encEmpty.data.size(), nullptr, 0);
        LSX_EXPECT_TRUE(rEmpty.ok() && rEmpty.written == 0u);
    }
}

LSX_TEST(Compress, InflateClampsOversizedHintAndGzipMemberCap) {
    const auto input = textData(128);
    const auto raw = encode(Format::RawDeflate, input);
    LSX_EXPECT_TRUE(raw.ok());
    const auto inflated = inflate(raw.data, 100u * 1024u * 1024u);
    LSX_EXPECT_EQ(inflated, input);

    const auto emptyGz = encode(Format::Gzip, {});
    LSX_EXPECT_TRUE(emptyGz.ok());
    std::vector<std::uint8_t> many20k;
    many20k.reserve(emptyGz.data.size() * 20000);
    for (int i = 0; i < 20000; ++i)
        many20k.insert(many20k.end(), emptyGz.data.begin(), emptyGz.data.end());
    const auto r20k = decode(Format::Gzip, many20k);
    LSX_EXPECT_TRUE(r20k.ok() && r20k.data.empty());

    std::vector<std::uint8_t> tooMany;
    tooMany.reserve(emptyGz.data.size() * 65537);
    for (int i = 0; i < 65537; ++i)
        tooMany.insert(tooMany.end(), emptyGz.data.begin(), emptyGz.data.end());
    LSX_EXPECT_EQ(decode(Format::Gzip, tooMany).status, Status::LimitExceeded);
}

LSX_TEST(Compress, LargeIncompressibleBoundSafe) {
    constexpr std::size_t size = 39100000u;
    std::vector<std::uint8_t> data(size);
    std::uint32_t x = 0x12345678u;
    for (std::size_t i = 0; i < size; ++i) {
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        data[i] = static_cast<std::uint8_t>(x);
    }
    const auto encoded = encode(Format::RawDeflate, data, MaxPlainSize, Level::Fastest);
    LSX_EXPECT_TRUE(encoded.ok());
    const auto decoded = decode(Format::RawDeflate, encoded.data);
    LSX_EXPECT_TRUE(decoded.ok() && decoded.data == data);
}
