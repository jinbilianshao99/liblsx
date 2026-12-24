/**
 * @file Compress.cpp
 * @brief 压缩模块实现（miniz + 自实现 RLE）
 */
#include "Compress/Compress.h"

#include <algorithm>
#include <limits>
#include <utility>

#include "miniz.h"

namespace LSX_LIB {
namespace Compress {

namespace
{
using Bytes = std::vector<std::uint8_t>;
constexpr auto maxInput = std::numeric_limits<unsigned int>::max();

void trimExcess(Bytes& bytes)
{
    // 显著压缩且要保留较大缓冲时才复制，避免每个短消息都重新分配。
    if (bytes.capacity() >= 4096 && bytes.size() < bytes.capacity() / 4)
        Bytes(bytes).swap(bytes);
}

CodecResult pack(const std::uint8_t* data, std::size_t len, Level level, Format format)
{
    if (len > maxInput) return {Status::LimitExceeded, {}};
    if (!data && len) return {Status::InvalidData, {}};
    const std::uint8_t empty = 0;
    if (!len) data = &empty; // miniz 即使输入长为 0 也会推进指针。
    const bool gzip = format == Format::Gzip;
    // 用 64 位计算压缩上界，避免 Windows x64 (LLP64) / ARM32 上 mz_ulong (32 位) 乘法回绕。
    const std::uint64_t n = static_cast<std::uint64_t>(len);
    const std::uint64_t boundA = 128u + (n * 110u) / 100u;
    const std::uint64_t boundB = 128u + n + ((n / 31744u) + 1u) * 5u;
    const std::uint64_t bound64 = std::max(boundA, boundB);
    const std::size_t overhead = gzip ? 18 : 0;
    if (bound64 > maxInput || bound64 > Bytes{}.max_size() - overhead)
        return {Status::LimitExceeded, {}};
    const std::size_t bound = static_cast<std::size_t>(bound64);
    Bytes out(bound + overhead);
    mz_stream stream{};
    const int window = format == Format::Zlib ? MZ_DEFAULT_WINDOW_BITS : -MZ_DEFAULT_WINDOW_BITS;
    if (mz_deflateInit2(&stream, std::clamp(static_cast<int>(level), 0, 10),
                        MZ_DEFLATED, window, 9, MZ_DEFAULT_STRATEGY) != MZ_OK)
        return {Status::CodecError, {}};
    stream.next_in = data;
    stream.avail_in = static_cast<unsigned int>(len);
    stream.next_out = out.data() + (gzip ? 10 : 0);
    stream.avail_out = static_cast<unsigned int>(bound);
    const int rc = mz_deflate(&stream, MZ_FINISH);
    mz_deflateEnd(&stream);
    if (rc != MZ_STREAM_END || stream.avail_in != 0) return {Status::CodecError, {}};
    out.resize(stream.total_out + overhead);
    if (gzip)
    {
        // 10 字节固定头（mtime=0，OS=Unix），尾部按小端写 CRC32、ISIZE。
        out[0] = 0x1f; out[1] = 0x8b; out[2] = 8; out[9] = 3;
        const auto crc = crc32(data, len);
        auto* tail = out.data() + out.size() - 8;
        for (unsigned i = 0; i < 4; ++i)
        {
            tail[i] = static_cast<std::uint8_t>(crc >> (8 * i));
            tail[i + 4] = static_cast<std::uint8_t>(len >> (8 * i));
        }
    }
    trimExcess(out);
    return {Status::Ok, std::move(out)};
}

// 每次只处理一个流，复用调用方初始化的 mz_stream。pos 指向下一个未消费的输入，used 是跨成员累计的有效输出。
Status unpackStream(mz_stream& stream, const std::uint8_t* data, std::size_t len, std::size_t& pos,
                    Bytes& out, std::size_t& used, std::size_t limit)
{
    stream.next_in = data + pos;
    stream.avail_in = static_cast<unsigned int>(len - pos);
    for (;;)
    {
        if (used == out.size() && used < limit)
            out.resize(std::min(limit, std::max<std::size_t>(1024, used * 2)));
        // 达到上限后仍需允许结束标记或后续空成员，但不再向结果写入。
        std::uint8_t probe = 0;
        stream.next_out = used < limit ? out.data() + used : &probe;
        const auto room = used < limit ? static_cast<unsigned int>(out.size() - used) : 1u;
        stream.avail_out = room;
        const auto before = stream.avail_in;
        const auto rc = mz_inflate(&stream, MZ_NO_FLUSH);
        const auto produced = room - stream.avail_out;
        if (produced > limit - used) return Status::LimitExceeded;
        used += produced;
        if (rc == MZ_STREAM_END)
        {
            pos = len - stream.avail_in;
            return Status::Ok;
        }
        if ((rc != MZ_OK && rc != MZ_BUF_ERROR) || (!produced && before == stream.avail_in))
            return Status::InvalidData;
    }
}

std::uint32_t readLE(const std::uint8_t* p, unsigned n)
{
    std::uint32_t result = 0;
    for (unsigned i = 0; i < n; ++i) result |= static_cast<std::uint32_t>(p[i]) << (8 * i);
    return result;
}

bool readGzipHeader(const std::uint8_t* data, std::size_t len, std::size_t& pos)
{
    const auto start = pos;
    if (len - pos < 10 || data[pos] != 0x1f || data[pos + 1] != 0x8b || data[pos + 2] != 8)
        return false;
    const auto flags = data[pos + 3];
    if (flags & 0xe0) return false;
    pos += 10;
    if (flags & 0x04) // FEXTRA
    {
        if (len - pos < 2) return false;
        const auto extra = readLE(data + pos, 2);
        pos += 2;
        if (extra > len - pos) return false;
        pos += extra;
    }
    for (unsigned flag : {0x08u, 0x10u}) // FNAME / FCOMMENT
    {
        if (!(flags & flag)) continue;
        while (pos < len && data[pos] != 0) ++pos;
        if (pos == len) return false;
        ++pos;
    }
    if (flags & 0x02) // FHCRC 取头部 CRC32 的低 16 位。
    {
        if (len - pos < 2 || (crc32(data + start, pos - start) & 0xffffu) != readLE(data + pos, 2))
            return false;
        pos += 2;
    }
    return len - pos > 8;
}

bool needsZlibDictionary(const std::uint8_t* data, std::size_t len) noexcept
{
    // RFC 1950：只有合法的 CMF/FLG、FDICT 标志及完整的 4 字节 DICTID 才能判定。
    if (len < 6) return false;
    const unsigned cmf = data[0], flg = data[1];
    return (cmf & 0x0f) == 8 && (cmf >> 4) <= 7 &&
           ((cmf << 8) + flg) % 31 == 0 && (flg & 0x20) != 0;
}

CodecResult unpack(const std::uint8_t* data, std::size_t len, Format format,
                   std::size_t limit, std::size_t hint = 0)
{
    if (!data || len == 0) return {Status::InvalidData, {}};
    if (len > maxInput) return {Status::LimitExceeded, {}};
    if (format == Format::Zlib && needsZlibDictionary(data, len))
        return {Status::UnsupportedDictionary, {}};
    hint = std::min(hint, limit);
    const auto initial = std::min(len, limit / 4) * 4;
    Bytes out(hint ? hint : std::min(limit, std::max<std::size_t>(1024, initial)));
    std::size_t pos = 0, used = 0;
    const int window = format == Format::Zlib ? MZ_DEFAULT_WINDOW_BITS : -MZ_DEFAULT_WINDOW_BITS;
    const bool gzip = format == Format::Gzip;
    mz_stream stream{};
    if (mz_inflateInit2(&stream, window) != MZ_OK) return {Status::CodecError, {}};
    struct End { mz_stream& s; ~End() { mz_inflateEnd(&s); } } end{stream};
    constexpr std::size_t maxGzipMembers = 65536;
    std::size_t members = 0;
    do
    {
        if (gzip)
        {
            if (members >= maxGzipMembers) return {Status::LimitExceeded, {}};
            if (!readGzipHeader(data, len, pos)) return {Status::InvalidData, {}};
            if (members > 0 && mz_inflateReset(&stream) != MZ_OK) return {Status::CodecError, {}};
            ++members;
        }
        const auto start = used;
        const auto status = unpackStream(stream, data, len, pos, out, used, limit);
        if (status != Status::Ok) return {status, {}};
        if (!gzip) break;
        if (len - pos < 8 || readLE(data + pos + 4, 4) != used - start)
            return {Status::InvalidData, {}};
        const auto crc = used == start ? 0u : crc32(out.data() + start, used - start);
        if (readLE(data + pos, 4) != crc) return {Status::InvalidData, {}};
        pos += 8;
    } while (pos < len);
    if (pos != len) return {Status::InvalidData, {}};
    out.resize(used);
    trimExcess(out);
    return {Status::Ok, std::move(out)};
}

BufferResult rle(const std::uint8_t* data, std::size_t len, std::uint8_t* out,
                 std::size_t capacity, bool encodeMode) noexcept
{
    if ((!data && len) || (!encodeMode && len % 2)) return {Status::InvalidData, 0};
    std::size_t written = 0;
    for (std::size_t i = 0; i < len;)
    {
        const auto value = data[i];
        if (encodeMode)
        {
            if (capacity - written < 2) return {Status::BufferTooSmall, 0};
            std::size_t run = 1;
            while (run < 255 && run < len - i && data[i + run] == value) ++run;
            if (out)
            {
                out[written] = value;
                out[written + 1] = static_cast<std::uint8_t>(run);
            }
            written += 2;
            i += run;
        }
        else
        {
            const auto run = data[i + 1];
            if (!run) return {Status::InvalidData, 0};
            if (run > MaxPlainSize - written) return {Status::LimitExceeded, 0};
            if (run > capacity - written) return {Status::BufferTooSmall, 0};
            if (out) std::fill_n(out + written, run, value);
            written += run;
            i += 2;
        }
    }
    return {Status::Ok, written};
}

CodecResult rleVector(const std::uint8_t* data, std::size_t len, bool encodeMode, std::size_t limit)
{
    // 先确定准确大小，再一次性申请输出；不按原文预留大量未用空间。
    auto size = rle(data, len, nullptr, limit, encodeMode);
    if (!size.ok())
        return {size.status == Status::BufferTooSmall ? Status::LimitExceeded : size.status, {}};
    Bytes out(size.written);
    const auto result = rle(data, len, out.data(), out.size(), encodeMode);
    if (!result.ok()) return {result.status, {}};
    return {Status::Ok, std::move(out)};
}
} // namespace

BufferResult rleEncodeTo(const std::uint8_t* data, std::size_t len, std::uint8_t* out,
                         std::size_t capacity) noexcept
{
    if (!out && capacity) return {Status::InvalidData, 0};
    if (len > MaxPlainSize) return {Status::LimitExceeded, 0};
    return rle(data, len, out, capacity, true);
}

BufferResult rleDecodeTo(const std::uint8_t* data, std::size_t len, std::uint8_t* out,
                         std::size_t capacity) noexcept
{
    if (!out && capacity) return {Status::InvalidData, 0};
    return rle(data, len, out, capacity, false);
}

BufferResult decodeTo(Format format, const std::uint8_t* data, std::size_t len,
                      std::uint8_t* out, std::size_t capacity) noexcept
{
    if (format == Format::Rle) return rleDecodeTo(data, len, out, capacity);
    if (!data || len == 0 || (!out && capacity)) return {Status::InvalidData, 0};
    if (format != Format::RawDeflate && format != Format::Zlib && format != Format::Gzip)
        return {Status::InvalidData, 0};

    const std::uint8_t* body = data;
    std::size_t bodyLen = len;
    int flags = TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF;
    std::uint32_t expectedCrc = 0;
    std::uint32_t expectedSize = 0;

    if (format == Format::Gzip)
    {
        std::size_t pos = 0;
        if (!readGzipHeader(data, len, pos)) return {Status::InvalidData, 0};
        body = data + pos;
        bodyLen = len - pos - 8;
        expectedCrc = readLE(data + len - 8, 4);
        expectedSize = readLE(data + len - 4, 4);
    }
    else if (format == Format::Zlib)
    {
        if (needsZlibDictionary(data, len)) return {Status::UnsupportedDictionary, 0};
        flags |= TINFL_FLAG_PARSE_ZLIB_HEADER;
    }

    tinfl_decompressor decoder;
    tinfl_init(&decoder);
    std::uint8_t dummy = 0;
    std::uint8_t* dst = capacity ? out : &dummy;
    std::size_t inLen = bodyLen;
    std::size_t outLen = capacity;
    const auto status = tinfl_decompress(&decoder, body, &inLen, dst, dst, &outLen, flags);
    if (status == TINFL_STATUS_HAS_MORE_OUTPUT) return {Status::BufferTooSmall, 0};
    if (status != TINFL_STATUS_DONE || inLen != bodyLen) return {Status::InvalidData, 0};
    if (format == Format::Gzip)
    {
        const auto actualCrc = outLen == 0 ? 0u : crc32(dst, outLen);
        if (static_cast<std::uint32_t>(outLen) != expectedSize || actualCrc != expectedCrc)
            return {Status::InvalidData, 0};
    }
    return {Status::Ok, outLen};
}

CodecResult encode(Format format, const Bytes& data, std::size_t maxPlain, Level level)
{
    if (data.size() > std::min(maxPlain, MaxPlainSize)) return {Status::LimitExceeded, {}};
    switch (format)
    {
    case Format::RawDeflate:
    case Format::Gzip:
    case Format::Zlib:
        return pack(data.data(), data.size(), level, format);
    case Format::Rle:
        return rleVector(data.data(), data.size(), true, Bytes{}.max_size());
    }
    return {Status::InvalidData, {}};
}

CodecResult decode(Format format, const Bytes& data, std::size_t maxPlain)
{
    const auto limit = std::min(maxPlain, MaxPlainSize);
    switch (format)
    {
    case Format::RawDeflate:
    case Format::Gzip:
    case Format::Zlib:
        return unpack(data.data(), data.size(), format, limit);
    case Format::Rle:
        return rleVector(data.data(), data.size(), false, limit);
    }
    return {Status::InvalidData, {}};
}

Bytes deflate(const std::uint8_t* data, std::size_t len, Level level)
{
    if (!len) return {};
    return pack(data, len, level, Format::RawDeflate).data;
}

Bytes inflate(const std::uint8_t* data, std::size_t len, std::size_t expected_size)
{
    return unpack(data, len, Format::RawDeflate, MaxPlainSize, expected_size).data;
}

Bytes zlibCompress(const Bytes& data, Level level)
{
    if (data.empty()) return {};
    return pack(data.data(), data.size(), level, Format::Zlib).data;
}

Bytes zlibDecompress(const Bytes& data)
{
    return decode(Format::Zlib, data).data;
}

Bytes gzipCompress(const Bytes& data, Level level)
{
    if (data.empty()) return {};
    return pack(data.data(), data.size(), level, Format::Gzip).data;
}

Bytes gzipDecompress(const Bytes& data)
{
    return decode(Format::Gzip, data).data;
}

Bytes rleEncode(const std::uint8_t* data, std::size_t len)
{
    return rleVector(data, len, true, Bytes{}.max_size()).data;
}

Bytes rleDecode(const std::uint8_t* data, std::size_t len)
{
    return rleVector(data, len, false, MaxPlainSize).data;
}

std::uint32_t crc32(const std::uint8_t* data, std::size_t len)
{
    return static_cast<std::uint32_t>(mz_crc32(MZ_CRC32_INIT, data, len));
}

std::uint32_t adler32(const std::uint8_t* data, std::size_t len)
{
    return static_cast<std::uint32_t>(mz_adler32(MZ_ADLER32_INIT, data, len));
}

} // namespace Compress
} // namespace LSX_LIB
