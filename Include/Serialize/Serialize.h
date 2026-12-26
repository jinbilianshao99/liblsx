/**
 * @file Serialize.h
 * @brief LIBLSX 工具库 - 二进制序列化模块
 * @details 提供 LSX_LIB::Serialize 命名空间下的轻量二进制编解码工具，
 *          面向嵌入式设备间通信协议（配合 DataTransfer 使用）：
 *  - BinaryWriter：写入固定宽度整数（小端）、varint、字符串、字节数组、TLV 字段
 *  - BinaryReader：对称读取；格式错误置 fail 标志；内存分配异常按标准库规则传播
 *
 * ### 编码约定
 *  - 多字节整数一律**小端**（与 x86/ARM 内存布局一致，跨平台传输需统一约定）
 *  - varint：LEB128 编码，负数请使用 zigzag 辅助（writeVarintZZ/readVarintZZ）
 *  - 字符串：varint 长度前缀 + 原始字节（不含结尾 NUL）
 *  - TLV：writeField(tag, ...) = varint(tag<<3 | wire_type) + payload，
 *    兼容 protobuf wire format 的字段跳过语义（未知字段可跳过）
 *
 * @author 连思鑫（jinbilianshao）
 * @date 2026-11-10
 * @version 1.0
 *
 * ### 使用示例
 * @code
 * #include "Serialize/Serialize.h"
 *
 * LSX_LIB::Serialize::BinaryWriter w;
 * w.writeVarint(42);
 * w.writeString("hello");
 * w.writeField(1, std::uint64_t{7});   // TLV 字段 tag=1
 *
 * LSX_LIB::Serialize::BinaryReader r(w.data());
 * auto v = r.readVarint();            // 42
 * auto s = r.readString();            // "hello"
 * const auto f = r.readField();
 * if (!r.fail() && f.tag == 1 && f.type == LSX_LIB::Serialize::WireType::Varint) {
 *     auto value = f.varint;           // 7
 *     (void)value;
 * }
 * @endcode
 */
#pragma once

#include <cstdint>
#include <cstddef>
#include <limits>
#include <functional>
#include <stdexcept>
#include <cstring>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace LSX_LIB {
namespace Serialize {

static_assert(sizeof(float) == 4 && std::numeric_limits<float>::is_iec559 &&
              sizeof(double) == 8 && std::numeric_limits<double>::is_iec559,
              "Serialize requires IEEE-754 binary32 float and binary64 double");

/// TLV 线路类型（对齐 protobuf wire format，便于互操作与未知字段跳过）
enum class WireType : std::uint8_t
{
    Varint = 0,          ///< varint 编码整数
    Fixed64 = 1,         ///< 8 字节定长（uint64/double）
    LengthDelimited = 2, ///< varint 长度前缀的字节串
    Fixed32 = 5          ///< 4 字节定长（uint32/float）
};

/// 解析失败的具体原因
enum class ReadError : std::uint8_t
{
    None = 0,
    OutOfBounds,     ///< 读取超出缓冲区
    LengthOverflow,  ///< varint 长度超限（>64 位或 > 预留上限）
    BadWireType,     ///< TLV 字段线路类型未知
    FieldTooLarge,   ///< 长度前缀字段超过调用者设置的字节上限
    TagOverflow      ///< TLV 字段编号无法用 uint32_t 表示
};

/**
 * @class BinaryWriter
 * @brief 小端二进制写入器
 * @details 写入追加到内部 vector，内存分配失败时可抛异常。
 */
class BinaryWriter
{
public:
    /// 预留容量（减少扩容）
    explicit BinaryWriter(std::size_t reserve = 256)
    {
        buf_.reserve(reserve);
    }

    // ---- 固定宽度整数（小端） ----

    void writeU8(std::uint8_t v)  { buf_.push_back(v); }

    void writeU16(std::uint16_t v)
    {
        const std::uint8_t tmp[2]{
            static_cast<std::uint8_t>(v),
            static_cast<std::uint8_t>(v >> 8)
        };
        buf_.insert(buf_.end(), tmp, tmp + 2);
    }

    void writeU32(std::uint32_t v)
    {
        std::uint8_t tmp[4];
        for (int i = 0; i < 4; ++i)
            tmp[i] = static_cast<std::uint8_t>(v >> (i * 8));
        buf_.insert(buf_.end(), tmp, tmp + 4);
    }

    void writeU64(std::uint64_t v)
    {
        std::uint8_t tmp[8];
        for (int i = 0; i < 8; ++i)
            tmp[i] = static_cast<std::uint8_t>(v >> (i * 8));
        buf_.insert(buf_.end(), tmp, tmp + 8);
    }

    void writeI8(std::int8_t v)   { writeU8(static_cast<std::uint8_t>(v)); }
    void writeI16(std::int16_t v) { writeU16(static_cast<std::uint16_t>(v)); }
    void writeI32(std::int32_t v) { writeU32(static_cast<std::uint32_t>(v)); }
    void writeI64(std::int64_t v) { writeU64(static_cast<std::uint64_t>(v)); }

    void writeF32(float v)
    {
        std::uint32_t bits;
        std::memcpy(&bits, &v, sizeof(bits));
        writeU32(bits);
    }

    void writeF64(double v)
    {
        std::uint64_t bits;
        std::memcpy(&bits, &v, sizeof(bits));
        writeU64(bits);
    }

    void writeBool(bool v) { writeU8(v ? 1 : 0); }

    // ---- varint（LEB128） ----

    /// 无符号 varint（LEB128，每字节低 7 位数据 + 最高位续传标志）
    void writeVarint(std::uint64_t v)
    {
        while (v >= 0x80)
        {
            buf_.push_back(static_cast<std::uint8_t>(v) | 0x80);
            v >>= 7;
        }
        buf_.push_back(static_cast<std::uint8_t>(v));
    }

    /// 有符号数 zigzag 编码 varint（-1→1, 1→2, -2→3...，小绝对值更省字节）
    void writeVarintZZ(std::int64_t v)
    {
        std::uint64_t zz = (static_cast<std::uint64_t>(v) << 1) ^
                           (v < 0 ? ~std::uint64_t{0} : std::uint64_t{0});
        writeVarint(zz);
    }

    // ---- 字符串与字节数组 ----

    /// varint 长度前缀 + 原始字节（无 NUL 结尾），预留总容量以提供更强异常安全。
    void writeString(const std::string& s)
    {
        buf_.reserve(buf_.size() + s.size() + 10);
        writeVarint(s.size());
        buf_.insert(buf_.end(), s.begin(), s.end());
    }

    void writeBytes(const std::uint8_t* data, std::size_t len)
    {
        if (len && !data) throw std::invalid_argument("Null byte source");
        // 写入长度前缀也可能引起扩容，因此别名必须先复制。
        if (len && aliasesBuffer(data))
        {
            const std::vector<std::uint8_t> snapshot(data, data + len);
            writeBytes(snapshot);
            return;
        }
        buf_.reserve(buf_.size() + len + 10);
        writeVarint(len);
        if (len) buf_.insert(buf_.end(), data, data + len);
    }

    void writeBytes(const std::vector<std::uint8_t>& v)
    {
        writeBytes(v.data(), v.size());
    }

    // ---- TLV 字段（对齐 protobuf wire format） ----

    /// 原始载荷：定宽为小端字节；Varint 为已编码的单个无符号 LEB128；
    /// LengthDelimited 不含长度前缀。无效参数在写入键之前抛 invalid_argument。
    void writeField(std::uint32_t tag, WireType type, const std::uint8_t* payload,
                    std::size_t len)
    {
        if (len && !payload) throw std::invalid_argument("Null TLV payload");
        switch (type)
        {
        case WireType::Fixed32:
        case WireType::Fixed64:
            if (len != (type == WireType::Fixed32 ? 4u : 8u))
                throw std::invalid_argument("Wrong fixed-width TLV size");
            break;
        case WireType::LengthDelimited:
            break;
        case WireType::Varint:
            if (len == 0 || len > 10 || payload[len - 1] >= 0x80 ||
                (len == 10 && payload[9] > 1))
                throw std::invalid_argument("Expected one encoded TLV varint");
            for (std::size_t i = 0; i + 1 < len; ++i)
                if (payload[i] < 0x80)
                    throw std::invalid_argument("Extra bytes after TLV varint");
            break;
        default:
            throw std::invalid_argument("Unknown TLV wire type");
        }
        if (len && aliasesBuffer(payload))
        {
            const std::vector<std::uint8_t> snapshot(payload, payload + len);
            writeField(tag, type, snapshot);
            return;
        }
        writeKey(tag, type);
        if (type == WireType::LengthDelimited) writeVarint(len);
        if (len) buf_.insert(buf_.end(), payload, payload + len);
    }

    void writeFixed32Field(std::uint32_t tag, std::uint32_t value)
    {
        writeKey(tag, WireType::Fixed32);
        writeU32(value);
    }

    void writeFixed64Field(std::uint32_t tag, std::uint64_t value)
    {
        writeKey(tag, WireType::Fixed64);
        writeU64(value);
    }

    void writeField(std::uint32_t tag, WireType type,
                    const std::vector<std::uint8_t>& payload)
    {
        writeField(tag, type, payload.data(), payload.size());
    }

    void writeField(std::uint32_t tag, std::uint64_t varint_value)
    {
        writeKey(tag, WireType::Varint);
        writeVarint(varint_value);
    }

    void writeField(std::uint32_t tag, std::int64_t varint_value)
    {
        writeKey(tag, WireType::Varint);
        writeVarintZZ(varint_value);
    }

    void writeField(std::uint32_t tag, const std::string& s)
    {
        writeField(tag, WireType::LengthDelimited,
                   reinterpret_cast<const std::uint8_t*>(s.data()), s.size());
    }

    // ---- 缓冲区访问 ----

    /// 左值只借用；右值交出独立容器，避免 Reader 借用即将销毁的 Writer。
    const std::vector<std::uint8_t>& data() const & noexcept { return buf_; }
    std::vector<std::uint8_t> data() && noexcept { return std::move(buf_); }
    std::vector<std::uint8_t> data() const && { return buf_; }
    std::size_t size() const { return buf_.size(); }
    void clear() { buf_.clear(); }

private:
    void writeKey(std::uint32_t tag, WireType type)
    {
        writeVarint((static_cast<std::uint64_t>(tag) << 3) |
                    static_cast<std::uint64_t>(type));
    }

    bool aliasesBuffer(const std::uint8_t* p) const
    {
        const std::less<const std::uint8_t*> less;
        return !buf_.empty() && !less(p, buf_.data()) && less(p, buf_.data() + buf_.size());
    }

    std::vector<std::uint8_t> buf_;
};

/**
 * @class BinaryReader
 * @brief 借用缓冲区的二进制读取器：格式错误置 fail 标志。
 * @details 面向解析不可信输入（网络对端）：任何越界/格式错误只置 fail，
 * 后续读取返回零值。使用字段前检查 fail()/error()。内存分配失败仍可抛异常。
 */
class BinaryReader
{
public:
    BinaryReader(const std::uint8_t* data, std::size_t size)
        : data_(data), size_(data ? size : 0)
    {
        if (!data && size) err_ = ReadError::OutOfBounds;
    }

    explicit BinaryReader(const std::vector<std::uint8_t>& v)
        : data_(v.data()), size_(v.size()) {}

    // 避免从临时容器借用内存。读取完成前保持原容器存活且不修改。
    BinaryReader(const std::vector<std::uint8_t>&&) = delete;

    // ---- 状态 ----

    /// 是否发生读取错误
    bool fail() const { return err_ != ReadError::None; }
    ReadError error() const { return err_; }
    /// 当前读取偏移
    std::size_t pos() const { return pos_; }
    /// 剩余可读字节数
    std::size_t remaining() const { return size_ - pos_; }
    /// 跳过 n 字节（越界置 fail）
    void skip(std::size_t n)
    {
        if (check(n)) pos_ += n;
    }

    // ---- 固定宽度整数（小端） ----

    std::uint8_t readU8()
    {
        if (!check(1)) return 0;
        return data_[pos_++];
    }

    std::uint16_t readU16()
    {
        if (!check(2)) return 0;
        std::uint16_t v = static_cast<std::uint16_t>(data_[pos_]) |
                          static_cast<std::uint16_t>(data_[pos_ + 1]) << 8;
        pos_ += 2;
        return v;
    }

    std::uint32_t readU32()
    {
        if (!check(4)) return 0;
        std::uint32_t v = 0;
        for (int i = 0; i < 4; ++i)
        {
            v |= static_cast<std::uint32_t>(data_[pos_ + i]) << (i * 8);
        }
        pos_ += 4;
        return v;
    }

    std::uint64_t readU64()
    {
        if (!check(8)) return 0;
        std::uint64_t v = 0;
        for (int i = 0; i < 8; ++i)
        {
            v |= static_cast<std::uint64_t>(data_[pos_ + i]) << (i * 8);
        }
        pos_ += 8;
        return v;
    }

    std::int8_t  readI8()  { return static_cast<std::int8_t>(readU8()); }
    std::int16_t readI16() { return static_cast<std::int16_t>(readU16()); }
    std::int32_t readI32() { return static_cast<std::int32_t>(readU32()); }
    std::int64_t readI64() { return static_cast<std::int64_t>(readU64()); }

    float readF32()
    {
        std::uint32_t bits = readU32();
        float v;
        std::memcpy(&v, &bits, sizeof(v));
        return v;
    }

    double readF64()
    {
        std::uint64_t bits = readU64();
        double v;
        std::memcpy(&v, &bits, sizeof(v));
        return v;
    }

    bool readBool()
    {
        std::uint8_t v = readU8();
        return v != 0;
    }

    // ---- varint（LEB128） ----

    /// 读取无符号 varint；最多消费 10 字节，超限置 LengthOverflow
    std::uint64_t readVarint()
    {
        std::uint64_t v = 0;
        int shift = 0;
        for (int i = 0; i < 10; ++i)   // 64 位 varint 最多 10 字节
        {
            if (!check(1)) return 0;
            std::uint8_t b = data_[pos_++];
            if (i == 9 && b > 1)
            {
                err_ = ReadError::LengthOverflow;
                return 0;
            }
            v |= static_cast<std::uint64_t>(b & 0x7F) << shift;
            if ((b & 0x80) == 0)
            {
                return v;
            }
            shift += 7;
        }
        err_ = ReadError::LengthOverflow;  // 连续 10 字节仍有续传位
        return 0;
    }

    /// 读取 zigzag 编码的 varint，还原为有符号数
    std::int64_t readVarintZZ()
    {
        return decodeZigZag(readVarint());
    }

    /// 解码已经读取的有符号 TLV 值，不再推进游标。
    static std::int64_t decodeZigZag(std::uint64_t zz) noexcept
    {
        const auto magnitude = static_cast<std::int64_t>(zz >> 1);
        return (zz & 1) ? -1 - magnitude : magnitude;
    }

    // ---- 字符串与字节数组 ----

    std::string readString()
    {
        std::uint64_t len = readVarint();
        // arm32 上 size_t 为 32 位：先判断 64 位长度是否可无损转换，
        // 否则 0x1_0000_0000 会截断成 0 并绕过 check() 越界检查。
        if (len > static_cast<std::uint64_t>((std::numeric_limits<std::size_t>::max)())) { err_ = ReadError::LengthOverflow; return {}; }
        if (fail() || !check(static_cast<std::size_t>(len))) return {};
        std::string s(reinterpret_cast<const char*>(data_ + pos_),
                      static_cast<std::size_t>(len));
        pos_ += static_cast<std::size_t>(len);
        return s;
    }

    /// 零拷贝读取 varint 长度前缀 + 字符串视图（不分配内存，视图随源缓冲存活）。
    bool readStringView(std::string_view& out) noexcept
    {
        const std::uint64_t len = readVarint();
        if (len > static_cast<std::uint64_t>((std::numeric_limits<std::size_t>::max)()))
        {
            err_ = ReadError::LengthOverflow;
            out = {};
            return false;
        }
        const auto n = static_cast<std::size_t>(len);
        if (fail() || !check(n))
        {
            out = {};
            return false;
        }
        out = std::string_view(reinterpret_cast<const char*>(data_ + pos_), n);
        pos_ += n;
        return true;
    }

    /// 零拷贝读取 varint 长度前缀 + 原始字节指针视图（不分配内存，视图随源缓冲存活）。
    bool readBytesView(const std::uint8_t*& out, std::size_t& out_len) noexcept
    {
        const std::uint64_t len = readVarint();
        if (len > static_cast<std::uint64_t>((std::numeric_limits<std::size_t>::max)()))
        {
            err_ = ReadError::LengthOverflow;
            out = nullptr;
            out_len = 0;
            return false;
        }
        const auto n = static_cast<std::size_t>(len);
        if (fail() || !check(n))
        {
            out = nullptr;
            out_len = 0;
            return false;
        }
        out = data_ + pos_;
        out_len = n;
        pos_ += n;
        return true;
    }

    /// 读取 varint 长度前缀 + 字节数组（与 writeBytes 对称）
    std::vector<std::uint8_t> readBytes()
    {
        std::uint64_t len = readVarint();
        if (len > static_cast<std::uint64_t>((std::numeric_limits<std::size_t>::max)())) { err_ = ReadError::LengthOverflow; return {}; }
        if (fail() || !check(static_cast<std::size_t>(len))) return {};
        std::vector<std::uint8_t> v(data_ + pos_, data_ + pos_ + static_cast<std::size_t>(len));
        pos_ += static_cast<std::size_t>(len);
        return v;
    }

    // ---- TLV 字段 ----

    /// TLV 字段读取结果
    struct Field
    {
        std::uint32_t tag = 0;
        WireType type = WireType::Varint;
        std::uint64_t varint = 0;                      ///< Varint、Fixed32 或 Fixed64 载荷
        std::vector<std::uint8_t> bytes;               ///< LengthDelimited 载荷
    };

    struct FieldHeader
    {
        std::uint32_t tag = 0;
        WireType type = WireType::Varint;
    };

    /// 私有 TLV 保留全部 uint32_t 编号；只读键，随后须读取或跳过一次载荷。
    FieldHeader readFieldHeader()
    {
        const auto key = readVarint();
        if (fail()) return {};
        if ((key >> 3) > (std::numeric_limits<std::uint32_t>::max)())
        {
            err_ = ReadError::TagOverflow;
            return {};
        }
        const auto type = static_cast<WireType>(key & 0x07);
        if (type != WireType::Varint && type != WireType::Fixed32 &&
            type != WireType::Fixed64 && type != WireType::LengthDelimited)
        {
            err_ = ReadError::BadWireType;
            return {};
        }
        return {static_cast<std::uint32_t>(key >> 3), type};
    }

    /// max_bytes 只限制 LengthDelimited 载荷。格式错误或超限后检查 fail()。
    Field readFieldPayload(FieldHeader header,
                           std::size_t max_bytes = (std::numeric_limits<std::size_t>::max)())
    {
        return consumeField(header, max_bytes, true);
    }

    /// 跳过载荷，不为未知字段复制数据。成功返回 true。
    bool skipFieldPayload(FieldHeader header,
                          std::size_t max_bytes = (std::numeric_limits<std::size_t>::max)())
    {
        consumeField(header, max_bytes, false);
        return !fail();
    }

    Field readField()
    {
        return readFieldPayload(readFieldHeader());
    }

    Field readFieldLimited(std::size_t max_bytes)
    {
        return readFieldPayload(readFieldHeader(), max_bytes);
    }

private:
    Field consumeField(FieldHeader header, std::size_t max_bytes, bool copy_bytes)
    {
        Field f;
        if (fail()) return f;
        f.tag = header.tag;
        f.type = header.type;
        switch (header.type)
        {
        case WireType::Varint: f.varint = readVarint(); break;
        case WireType::Fixed64: f.varint = readU64(); break;
        case WireType::Fixed32: f.varint = readU32(); break;
        case WireType::LengthDelimited:
        {
            const auto len = readVarint();
            if (fail()) break;
            if (len > (std::numeric_limits<std::size_t>::max)())
            {
                err_ = ReadError::LengthOverflow;
                break;
            }
            const auto n = static_cast<std::size_t>(len);
            if (n > max_bytes)
            {
                err_ = ReadError::FieldTooLarge;
                break;
            }
            if (!check(n)) break;
            if (copy_bytes && n) f.bytes.assign(data_ + pos_, data_ + pos_ + n);
            pos_ += n;
            break;
        }
        default: err_ = ReadError::BadWireType; break;
        }
        return f;
    }

    /// 确认还有 n 字节可读；不足置 OutOfBounds
    bool check(std::size_t n)
    {
        if (err_ != ReadError::None)
        {
            return false;   // 已失败：后续读取一律短路
        }
        if (size_ - pos_ < n)
        {
            err_ = ReadError::OutOfBounds;
            return false;
        }
        return true;
    }

    const std::uint8_t* data_;
    std::size_t size_;
    std::size_t pos_ = 0;
    ReadError err_ = ReadError::None;
};

/**
 * @class FixedBinaryWriter
 * @brief 零堆分配、无异常的小端二进制写入器，写入调用方提供的固定缓冲区。
 */
class FixedBinaryWriter
{
public:
    FixedBinaryWriter(std::uint8_t* buffer, std::size_t capacity) noexcept
        : data_(buffer), capacity_(buffer ? capacity : 0) {}

    std::size_t size() const noexcept { return pos_; }
    std::size_t capacity() const noexcept { return capacity_; }
    std::size_t remaining() const noexcept { return capacity_ - pos_; }
    void reset() noexcept { pos_ = 0; }
    const std::uint8_t* data() const noexcept { return data_; }

    bool writeU8(std::uint8_t v) noexcept
    {
        if (remaining() < 1) return false;
        data_[pos_++] = v;
        return true;
    }

    bool writeU16(std::uint16_t v) noexcept
    {
        if (remaining() < 2) return false;
        data_[pos_++] = static_cast<std::uint8_t>(v);
        data_[pos_++] = static_cast<std::uint8_t>(v >> 8);
        return true;
    }

    bool writeU32(std::uint32_t v) noexcept
    {
        if (remaining() < 4) return false;
        for (int i = 0; i < 4; ++i)
            data_[pos_ + i] = static_cast<std::uint8_t>(v >> (i * 8));
        pos_ += 4;
        return true;
    }

    bool writeU64(std::uint64_t v) noexcept
    {
        if (remaining() < 8) return false;
        for (int i = 0; i < 8; ++i)
            data_[pos_ + i] = static_cast<std::uint8_t>(v >> (i * 8));
        pos_ += 8;
        return true;
    }

    bool writeI8(std::int8_t v) noexcept   { return writeU8(static_cast<std::uint8_t>(v)); }
    bool writeI16(std::int16_t v) noexcept { return writeU16(static_cast<std::uint16_t>(v)); }
    bool writeI32(std::int32_t v) noexcept { return writeU32(static_cast<std::uint32_t>(v)); }
    bool writeI64(std::int64_t v) noexcept { return writeU64(static_cast<std::uint64_t>(v)); }

    bool writeF32(float v) noexcept
    {
        std::uint32_t bits = 0;
        std::memcpy(&bits, &v, sizeof(bits));
        return writeU32(bits);
    }

    bool writeF64(double v) noexcept
    {
        std::uint64_t bits = 0;
        std::memcpy(&bits, &v, sizeof(bits));
        return writeU64(bits);
    }

    bool writeBool(bool v) noexcept { return writeU8(v ? 1 : 0); }

    bool writeVarint(std::uint64_t v) noexcept
    {
        std::uint8_t tmp[10];
        std::size_t n = 0;
        while (v >= 0x80u)
        {
            tmp[n++] = static_cast<std::uint8_t>(v) | 0x80u;
            v >>= 7;
        }
        tmp[n++] = static_cast<std::uint8_t>(v);
        if (remaining() < n) return false;
        std::memcpy(data_ + pos_, tmp, n);
        pos_ += n;
        return true;
    }

    bool writeBytes(const std::uint8_t* src, std::size_t len) noexcept
    {
        if (len && !src) return false;
        const std::size_t saved = pos_;
        if (!writeVarint(len)) return false;
        if (remaining() < len)
        {
            pos_ = saved;
            return false;
        }
        if (len) std::memcpy(data_ + pos_, src, len);
        pos_ += len;
        return true;
    }

    bool writeString(std::string_view s) noexcept
    {
        return writeBytes(reinterpret_cast<const std::uint8_t*>(s.data()), s.size());
    }

private:
    std::uint8_t* data_ = nullptr;
    std::size_t capacity_ = 0;
    std::size_t pos_ = 0;
};

} // namespace Serialize
} // namespace LSX_LIB
