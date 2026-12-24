/**
 * @file test_checksum.cpp
 * @brief Checksum 模块深度测试：标准向量 / 增量一致性 / 边界
 */
#include "../tests/test_framework.h"

#include <algorithm>
#include <string>
#include <vector>

#include "Checksum/Checksum.h"

using namespace LSX_LIB::Checksum;

static std::vector<std::uint8_t> bytes(const std::string& s)
{
    return std::vector<std::uint8_t>(s.begin(), s.end());
}

LSX_TEST(Checksum, Crc32StandardVector) {
    // "123456789" → 0xCBF43926（CRC32/ISO-HDLC 标准向量，与 zlib 一致）
    auto d = bytes("123456789");
    LSX_EXPECT_EQ(Crc32::calc(d.data(), d.size()), std::uint32_t(0xCBF43926u));
}

LSX_TEST(Checksum, Crc32Empty) {
    LSX_EXPECT_EQ(Crc32::calc(nullptr, 0), std::uint32_t(0u));
}

LSX_TEST(Checksum, Crc16CcittFalseStandardVector) {
    // "123456789" → 0x29B1
    auto d = bytes("123456789");
    LSX_EXPECT_EQ(Crc16CcittFalse::calc(d.data(), d.size()), std::uint16_t(0x29B1u));
}

LSX_TEST(Checksum, Crc16ModbusStandardVector) {
    // Modbus 常见测试帧 01 03 00 00 00 01 → CRC 计算值 0x0A84（帧上低字节在前为 84 0A）
    std::uint8_t frame[] = {0x01, 0x03, 0x00, 0x00, 0x00, 0x01};
    Crc16Modbus c; c.update(frame, sizeof(frame));
    LSX_EXPECT_EQ(c.value(), std::uint16_t(0x0A84u));
    LSX_EXPECT_EQ(c.littleEndian(), std::uint16_t(0x840Au));
    LSX_EXPECT_EQ(c.wireBytes()[0], 0x84u);
    LSX_EXPECT_EQ(c.wireBytes()[1], 0x0Au);
}

LSX_TEST(Checksum, Crc8StandardVector) {
    // "123456789" → 0xF4（CRC-8/SMBUS, poly 0x07, init 0）
    auto d = bytes("123456789");
    LSX_EXPECT_EQ(Crc8::calc(d.data(), d.size()), std::uint8_t(0xF4u));
}

LSX_TEST(Checksum, IncrementalEqualsOneShot) {
    auto d = bytes("The quick brown fox jumps over the lazy dog");
    Crc32 one; one.update(d.data(), d.size());
    Crc32 inc;
    for (std::size_t i = 0; i < d.size(); i += 5)
        inc.update(d.data() + i, std::min<std::size_t>(5, d.size() - i));
    LSX_EXPECT_EQ(one.value(), inc.value());
}

LSX_TEST(Checksum, ResetRestartsCalculation) {
    auto d = bytes("123456789");
    Crc32 c;
    c.update(d.data(), d.size());
    std::uint32_t first = c.value();
    c.reset();
    c.update(d.data(), d.size());
    LSX_EXPECT_EQ(first, c.value());
    c.reset();
    LSX_EXPECT_EQ(c.value(), std::uint32_t(0u));
}

LSX_TEST(Checksum, SimpleChecksums) {
    std::uint8_t d[] = {1, 2, 3, 4, 5};
    LSX_EXPECT_EQ(sum8(d, 5), std::uint8_t(15));
    LSX_EXPECT_EQ(sum8Complement(d, 5), std::uint8_t(241));
    LSX_EXPECT_EQ(xor8(d, 5), std::uint8_t(1));
    // 补码校验：整帧和为 0
    std::uint8_t full[] = {1, 2, 3, 4, 5, sum8Complement(d, 5)};
    LSX_EXPECT_EQ(sum8(full, 6), std::uint8_t(0));
}

LSX_TEST(Checksum, Fletcher16StandardVector) {
    auto d = bytes("abcde");
    LSX_EXPECT_EQ(fletcher16(d.data(), d.size()), std::uint16_t(0xC8F0u));
}

LSX_TEST(Checksum, LargeBufferDeterministic) {
    std::vector<std::uint8_t> big(64 * 1024);
    for (std::size_t i = 0; i < big.size(); ++i) big[i] = static_cast<std::uint8_t>(i * 7 + 3);
    // 使用独立的 zlib.crc32 参考值，而非将同一计算结果与自己比较。
    LSX_EXPECT_EQ(Crc32::calc(big.data(), big.size()), std::uint32_t(0xD660AF09u));
}

template<class Crc>
static void checkSplits(std::uint32_t initial, std::uint32_t reference)
{
    const auto data = bytes("123456789");
    Crc state;
    for (std::size_t cut = 0; cut <= data.size(); ++cut) {
        state.reset();
        LSX_EXPECT_EQ(state.value(), initial);
        state.update(data.data(), cut);
        state.update(nullptr, 0);
        state.update(data.data() + cut, data.size() - cut);
        LSX_EXPECT_EQ(state.value(), reference);
    }
}

LSX_TEST(Checksum, EverySplitAndResetForAllCrcTypes) {
    checkSplits<Crc8>(0, 0xF4);
    checkSplits<Crc16Modbus>(0xFFFF, 0x4B37);
    checkSplits<Crc16CcittFalse>(0xFFFF, 0x29B1);
    checkSplits<Crc32>(0, 0xCBF43926u);
}

LSX_TEST(Checksum, EmptyAndWrappingSums) {
    const std::uint8_t data[] = {255, 1};
    LSX_EXPECT_EQ(sum8(data, sizeof(data)), 0);
    LSX_EXPECT_EQ(sum8Complement(data, sizeof(data)), 0);
    LSX_EXPECT_EQ(xor8(data, sizeof(data)), 254);
    LSX_EXPECT_EQ(fletcher16(data, sizeof(data)), 0x0101);
    LSX_EXPECT_EQ(sum8(nullptr, 0), 0);
    LSX_EXPECT_EQ(sum8Complement(nullptr, 0), 0);
    LSX_EXPECT_EQ(xor8(nullptr, 0), 0);
    LSX_EXPECT_EQ(fletcher16(nullptr, 0), 0);
}

LSX_TEST(Checksum, Crc32cAndOptimizedEquivalence) {
    auto d = bytes("123456789");
    LSX_EXPECT_EQ(Crc32c::calc(d.data(), d.size()), std::uint32_t(0xE3069283u));
    checkSplits<Crc32c>(0u, 0xE3069283u);

    // Compare block-reduced fletcher16 against reference byte-by-byte formula on lengths 0..256
    std::vector<std::uint8_t> buf(300);
    for (std::size_t i = 0; i < buf.size(); ++i) buf[i] = static_cast<std::uint8_t>((i * 37 + 13) & 0xFF);
    for (std::size_t n = 0; n <= 256; ++n) {
        std::uint32_t s1 = 0, s2 = 0;
        for (std::size_t i = 0; i < n; ++i) {
            s1 = (s1 + buf[i]) % 255u;
            s2 = (s2 + s1) % 255u;
        }
        const auto ref = static_cast<std::uint16_t>((s2 << 8) | s1);
        LSX_EXPECT_EQ(fletcher16(buf.data(), n), ref);
    }

    // Check unaligned slicing-by-4 CRC32 against single-byte updates
    for (std::size_t off = 0; off < 4; ++off) {
        for (std::size_t len = 0; len <= 128; ++len) {
            Crc32 bulk, single;
            bulk.update(buf.data() + off, len);
            for (std::size_t i = 0; i < len; ++i) single.update(buf.data() + off + i, 1);
            LSX_EXPECT_EQ(bulk.value(), single.value());
        }
    }
}
