/**
 * @file example_compress.cpp
 * @brief LIBLSX Compress 模块使用示例
 *
 * 演示内容：
 *   deflate/inflate（原始 DEFLATE）、zlib、gzip（带 CRC32 校验）、RLE、crc32/adler32。
 *
 * 关键点：
 *   - 旧向量接口不能区分空原文和失败；建议新代码用 encode/decode。
 *   - gzip 自带 CRC32 + ISIZE 完整性校验，解压失败（校验不过）返回空。
 *   - RLE 适合重复度高的数据（如 ADC 采样），对不重复数据会膨胀，选型注意。
 */

#include "example_check.h"

#include "Compress/Compress.h"

#include <algorithm>
#include <cstdint>
#include <iostream>
#include <string>
#include <vector>

namespace cp = LSX_LIB::Compress;

int main() try
{
    std::cout << "===== Compress 压缩模块示例 =====\n";

    const auto emptyFile = cp::encode(cp::Format::Gzip, {}, 1024);
    example::check(emptyFile.ok(), "空原文生成标准 gzip 成员");
    const auto emptyResult = cp::decode(cp::Format::Gzip, emptyFile.data, 1024);
    example::check(emptyResult.ok() && emptyResult.data.empty(), "成功解码 0 字节原文");

    // 构造一段可压缩的数据（重复度高）
    std::string raw = "LIBLSX is a lightweight C++ utility library. ";
    for (int i = 0; i < 20; ++i) raw += raw.substr(0, 40);   // 制造重复

    // ---- 1) 原始 DEFLATE ----
    auto d = cp::deflate(raw);
    auto d_back = cp::inflate(d);
    std::cout << "  deflate: " << raw.size() << " -> " << d.size() << " 字节"
              << "，解压回 " << d_back.size() << " 字节，一致=" 
              << (std::string(d_back.begin(), d_back.end()) == raw ? "是" : "否") << "\n";

    // ---- 2) zlib（发送端不要开启预置字典）----
    auto z = cp::zlibCompress({raw.begin(), raw.end()});
    const auto decoded = cp::decode(cp::Format::Zlib, z);
    example::check(decoded.status != cp::Status::UnsupportedDictionary,
                   "请发送端关闭 zlib 预置字典后重新压缩");
    example::check(decoded.ok(), "zlib 解码失败");
    const auto& z_back = decoded.data;
    std::cout << "  zlib: " << raw.size() << " -> " << z.size() << " 字节"
              << "，解压回 " << z_back.size() << " 字节\n";

    // ---- 3) gzip（带 CRC32 完整性校验）----
    auto g = cp::gzipCompress({raw.begin(), raw.end()});
    auto g_back = cp::gzipDecompress(g);
    std::cout << "  gzip: " << raw.size() << " -> " << g.size() << " 字节"
              << "，解压回 " << g_back.size() << " 字节，一致=" 
              << (std::string(g_back.begin(), g_back.end()) == raw ? "是" : "否") << "\n";

    // ---- 4) RLE（重复数据专用）----
    std::vector<std::uint8_t> runs = {0xAA, 0xAA, 0xAA, 0xAA, 0xBB, 0xBB};
    auto r = cp::rleEncode(runs);
    auto r_back = cp::rleDecode(r);
    std::cout << "  RLE: " << runs.size() << " -> " << r.size() << " 字节"
              << "，解压回 " << r_back.size() << " 字节，一致=" 
              << (r_back == runs ? "是" : "否") << "\n";

    // 无堆版本：更大的输入应先分为独立帧，每帧原文不超过 MaxPlainSize。
    const std::uint8_t samples[]{4, 4, 4, 4};
    static_assert(sizeof samples <= cp::MaxPlainSize);
    std::uint8_t packedRuns[2 * sizeof samples], restored[sizeof samples];
    const auto enc = cp::rleEncodeTo(samples, sizeof samples, packedRuns, sizeof packedRuns);
    example::check(enc.ok(), "固定缓冲区 RLE 编码失败");
    const auto dec = cp::rleDecodeTo(packedRuns, enc.written, restored, sizeof restored);
    example::check(dec.ok() && dec.written == sizeof samples &&
                   std::equal(samples, samples + sizeof samples, restored), "固定缓冲区 RLE 回环");

    // ---- 5) crc32 / adler32 ----
    std::cout << "  crc32(raw) = 0x" << std::hex
              << cp::crc32(reinterpret_cast<const std::uint8_t*>(raw.data()), raw.size())
              << std::dec << "\n";

    const std::vector<std::uint8_t> expected(raw.begin(), raw.end());
    example::check(d_back == expected && z_back == expected && g_back == expected && r_back == runs,
                   "四种压缩格式均能还原原始数据");
    // 已知原文长度时可给 inflate 提示；实际长度仍要由调用方核对。
    for (auto level : {cp::Level::NoCompression, cp::Level::Fastest,
                       cp::Level::Default, cp::Level::Best}) {
        const auto packed = cp::deflate(expected.data(), expected.size(), level);
        example::check(cp::inflate(packed.data(), packed.size(), expected.size()) == expected,
                       "指定级别及原文长度的 DEFLATE 回环");
        example::check(cp::zlibDecompress(cp::zlibCompress(expected, level)) == expected &&
                       cp::gzipDecompress(cp::gzipCompress(expected, level)) == expected,
                       "指定级别的 zlib/gzip 回环");
    }
    example::check(r == std::vector<std::uint8_t>{0xAA, 4, 0xBB, 2} &&
                   cp::rleDecode({0xAA, 0}).empty() && cp::rleDecode({0xAA}).empty(),
                   "RLE 的值/次数布局及非法计数");
    example::check(z.size() >= 6 && g.size() >= 18, "封装头尾长度");
    z.back() ^= 1;
    example::check(cp::zlibDecompress(z).empty(), "拒绝 Adler-32 损坏的 zlib 数据");
    const std::uint8_t abc[] = {'a', 'b', 'c'};
    example::check(cp::crc32(abc, sizeof(abc)) == 0x352441C2 &&
                   cp::adler32(abc, sizeof(abc)) == 0x024D0127, "完整性校验标准向量");
    g[g.size() - 8] ^= 1; // gzip 尾部前四字节存放 CRC32。
    example::check(cp::gzipDecompress(g).empty(), "拒绝 CRC32 损坏的 gzip 数据");
    return 0;
}
catch (const std::exception& error)
{
    return example::fail(error);
}
