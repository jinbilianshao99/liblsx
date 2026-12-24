/**
 * @file Compress.h
 * @brief LIBLSX 工具库 - 压缩模块
 * @details 提供 LSX_LIB::Compress 命名空间下的压缩能力：
 *  - deflate / inflate：基于 vendor 的 miniz 3.1.2（MIT），RFC 1951 原始 DEFLATE
 *  - zlibCompress / zlibDecompress：RFC 1950 zlib 封装（带 Adler-32 校验尾，不支持预置字典）
 *  - gzipCompress / gzipDecompress：RFC 1952 gzip 封装
 *  - rleEncode / rleDecode：自实现的游程编码（MCU 上比 DEFLATE 轻，适合传感器连续重复数据）
 *  - crc32 / adler32：直接复用 miniz 的实现
 *
 * 旧编解码接口用空 vector 表示空结果或失败；需区分请用 encode / decode。
 * 校验和返回整数；容器操作可能抛出分配或长度异常。
 *
 * @author 连思鑫（jinbilianshao）
 * @date 2026-11-11
 * @version 1.0
 
 *
 * ### 线程安全 (@thread_safety)
 * 全部函数为纯计算（无共享状态），天然线程安全。
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace LSX_LIB {
namespace Compress {

/// 压缩级别 0（仅存储）~ 10（最大压缩）
enum class Level : int
{
    NoCompression = 0,
    Fastest = 1,
    Default = 6,
    Best = 10
};

// ---------- 带状态的配对接口 ----------
inline constexpr std::size_t MaxPlainSize = 64u * 1024u * 1024u;
enum class Format { RawDeflate, Zlib, Gzip, Rle };
enum class Status
{
    Ok, InvalidData, LimitExceeded, CodecError, BufferTooSmall,
    UnsupportedDictionary  ///< zlib 头声明了预置字典；未校验后续数据。
};

struct CodecResult
{
    Status status;
    std::vector<std::uint8_t> data;
    bool ok() const noexcept { return status == Status::Ok; }
};

/// maxPlain 限制原文字节数（编码输入、解码输出），最高 64 MiB。0 只允许空原文。
/// 允许空原文：DEFLATE、zlib、gzip 生成标准空流，RLE 生成空序列。
[[nodiscard]] CodecResult encode(Format format, const std::vector<std::uint8_t>& data,
                                 std::size_t maxPlain = MaxPlainSize, Level level = Level::Default);
/// zlib 仅支持无预置字典的流；遇到带 DICTID 的 FDICT 头返回 UnsupportedDictionary。
[[nodiscard]] CodecResult decode(Format format, const std::vector<std::uint8_t>& data,
                                 std::size_t maxPlain = MaxPlainSize);

struct BufferResult
{
    Status status;
    std::size_t written;
    bool ok() const noexcept { return status == Status::Ok; }
};

/// 无堆 RLE：输入和输出区域不可重叠。失败时 written 为 0，忽略输出区内容。
/// 单帧原文不得超过 MaxPlainSize，否则返回 LimitExceeded。编码结果最多为原文的两倍。
[[nodiscard]] BufferResult rleEncodeTo(const std::uint8_t* data, std::size_t len,
                                       std::uint8_t* out, std::size_t capacity) noexcept;
/// 上限针对还原后的原文，不是编码后的输入长度。超限返回 LimitExceeded。
[[nodiscard]] BufferResult rleDecodeTo(const std::uint8_t* data, std::size_t len,
                                       std::uint8_t* out, std::size_t capacity) noexcept;

/// 解码恰好一个流（RawDeflate/Zlib/单成员 Gzip，或 Rle）到调用方缓冲区（不分配堆内存）。
/// 有尾随字节、多个 gzip 成员、CRC/ISIZE/Adler 不符时返回 InvalidData；输出放不下返回 BufferTooSmall；
/// zlib 预置字典返回 UnsupportedDictionary。成功时 written 为原文长度。
[[nodiscard]] BufferResult decodeTo(Format format, const std::uint8_t* data, std::size_t len,
                                    std::uint8_t* out, std::size_t capacity) noexcept;

// ---------- DEFLATE（RFC 1951 原始流） ----------
// 旧编码器可供外部工具使用；同库解码最多 64 MiB，较大数据请分块。

std::vector<std::uint8_t> deflate(const std::uint8_t* data, std::size_t len,
                                  Level level = Level::Default);
inline std::vector<std::uint8_t> deflate(const std::vector<std::uint8_t>& d,
                                         Level level = Level::Default)
{
    return deflate(d.data(), d.size(), level);
}
inline std::vector<std::uint8_t> deflate(const std::string& s,
                                         Level level = Level::Default)
{
    return deflate(reinterpret_cast<const std::uint8_t*>(s.data()), s.size(), level);
}

/// @param expected_size 初始分配提示（不是长度断言），0 自动扩张，最高 64 MiB
std::vector<std::uint8_t> inflate(const std::uint8_t* data, std::size_t len,
                                  std::size_t expected_size = 0);
inline std::vector<std::uint8_t> inflate(const std::vector<std::uint8_t>& d,
                                         std::size_t expected_size = 0)
{
    return inflate(d.data(), d.size(), expected_size);
}

// ---------- zlib 封装（RFC 1950，带 2 字节头 + 4 字节 Adler-32 尾） ----------

std::vector<std::uint8_t> zlibCompress(const std::vector<std::uint8_t>& data,
                                       Level level = Level::Default);
std::vector<std::uint8_t> zlibDecompress(const std::vector<std::uint8_t>& data);

// ---------- gzip 封装（RFC 1952） ----------

std::vector<std::uint8_t> gzipCompress(const std::vector<std::uint8_t>& data,
                                       Level level = Level::Default);
/// 按序合并并分别校验全部成员；共享 64 MiB 解码上限。
std::vector<std::uint8_t> gzipDecompress(const std::vector<std::uint8_t>& data);

// ---------- 轻量 RLE（自实现） ----------

/**
 * @brief 游程编码：连续相同字节压成 [value, count] 对（count 1..255）
 * @details 对不重复数据会膨胀（最差 2 倍），仅适合重复度高的场景（如 ADC 采样、位图）。
 * 旧 rleEncode 仍允许为外部工具编码超过 MaxPlainSize 的原文；同库回环请分帧。
 */
std::vector<std::uint8_t> rleEncode(const std::uint8_t* data, std::size_t len);
inline std::vector<std::uint8_t> rleEncode(const std::vector<std::uint8_t>& d)
{
    return rleEncode(d.data(), d.size());
}
/// 解码：输入必须是偶数长度且 count 非 0，否则返回空
std::vector<std::uint8_t> rleDecode(const std::uint8_t* data, std::size_t len);
inline std::vector<std::uint8_t> rleDecode(const std::vector<std::uint8_t>& d)
{
    return rleDecode(d.data(), d.size());
}

// ---------- 校验和（复用 miniz 实现） ----------

std::uint32_t crc32(const std::uint8_t* data, std::size_t len);
std::uint32_t adler32(const std::uint8_t* data, std::size_t len);

} // namespace Compress
} // namespace LSX_LIB
