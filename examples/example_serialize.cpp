/**
 * @file example_serialize.cpp
 * @brief LIBLSX Serialize 模块使用示例
 *
 * 演示内容：
 *   1. 定宽整数（小端）/ 浮点 / 布尔 编解码
 *   2. varint（LEB128）与 zigzag 有符号编码
 *   3. 长度前缀字符串与字节数组
 *   4. 私有 TLV 字段（按约定检查类型，未知标签可跳过）
 *   5. 格式错误置 fail；复制载荷时资源分配异常仍可传播
 *
 * 关键点：
 *   - 多字节整数一律小端；字符串/字节数组是「varint 长度 + 原始字节」。
 *   - BinaryReader 任何越界/格式错误只置 fail()，后续读返回零值，调用方最后统一检查。
 */

#include "example_check.h"

#include "Serialize/Serialize.h"

#include <cstdint>
#include <iostream>
#include <string>
#include <vector>

namespace se = LSX_LIB::Serialize;

int main() try
{
    std::cout << "===== Serialize 二进制序列化示例 =====\n";

    // ---- 1) 写入 ----
    se::BinaryWriter w;
    w.writeU8(0xAB);                    // 定宽整数（小端）
    w.writeU16(0x1234);
    w.writeU32(0x12345678);
    w.writeU64(0x123456789ABCDEF0ULL);
    w.writeI8(-8);
    w.writeI16(-16);
    w.writeI32(-42);
    w.writeI64(-64);
    w.writeF32(3.5f);
    w.writeF64(0.125);
    w.writeBool(true);                  // 布尔（1 字节）
    w.writeVarint(300);                 // varint：300 -> 2 字节
    w.writeVarintZZ(-3);                // zigzag：-3 -> 5（省字节）
    w.writeString("hello");
    w.writeBytes(std::vector<std::uint8_t>{0, 1, 255});
    w.writeField(1, static_cast<std::uint64_t>(7));  // TLV 字段 tag=1（显式 uint64 消歧义）
    w.writeField(2, std::string("device-01"));       // TLV 字符串字段

    std::cout << "  编码总字节数: " << w.size() << "\n";

    // ---- 2) 对称读取 ----
    se::BinaryReader r(w.data());
    example::check(r.readU8() == 0xAB && r.readU16() == 0x1234 &&
                   r.readU32() == 0x12345678 && r.readU64() == 0x123456789ABCDEF0ULL, "定宽无符号整数");
    example::check(r.readI8() == -8 && r.readI16() == -16 && r.readI32() == -42 &&
                   r.readI64() == -64, "定宽有符号整数");
    example::check(r.readF32() == 3.5f && r.readF64() == 0.125 && r.readBool(),
                   "浮点数和布尔值");
    example::check(r.readVarint() == 300 && r.readVarintZZ() == -3 && r.readString() == "hello",
                   "varint、ZigZag 和字符串");
    example::check(r.readBytes() == std::vector<std::uint8_t>{0, 1, 255}, "含零字节的二进制数据");

    auto f1 = r.readField();
    example::check(!r.fail() && f1.tag == 1 && f1.type == se::WireType::Varint, "编号字段类型");
    std::cout << "  field tag=" << f1.tag << " varint=" << f1.varint << "\n";
    auto f2 = r.readField();
    example::check(!r.fail() && f2.tag == 2 && f2.type == se::WireType::LengthDelimited, "名称字段类型");
    std::cout << "  field tag=" << f2.tag
              << " bytes=" << std::string(f2.bytes.begin(), f2.bytes.end()) << "\n";

    std::cout << "  读取后 fail 标志: " << (r.fail() ? "置位" : "未置位") << "\n";

    // ---- 3) 不可信输入：越界不抛异常，只置 fail ----
    const std::uint8_t bad[] = {0xFF, 0xFF};   // 声称 varint 却截断
    se::BinaryReader br(bad, sizeof(bad));
    auto v = br.readVarint();
    std::cout << "  损坏输入 readVarint=" << v << "，fail=" 
              << (br.fail() ? "true（应检查）" : "false") << "\n";

    example::check(f1.varint == 7 &&
                   std::string(f2.bytes.begin(), f2.bytes.end()) == "device-01" &&
                   r.remaining() == 0, "TLV 数据与结束位置");
    example::check(v == 0 && br.fail() && br.error() == se::ReadError::OutOfBounds,
                   "截断的 varint 置失败状态");

    // ---- 4) 固定宽度 TLV 的字节序由调用者给定。以下显式提供小端字节。----
    se::BinaryWriter packet;
    packet.writeU8(1); // 版本号
    const std::uint8_t id[] = {0x78, 0x56, 0x34, 0x12};
    packet.writeField(3, se::WireType::Fixed32, id, sizeof(id));
    packet.writeField(99, std::string("future")); // 旧协议不处理此 tag
    packet.writeField(4, se::WireType::Fixed64, std::vector<std::uint8_t>{1, 0, 0, 0, 0, 0, 0, 1});
    packet.writeField(5, std::int64_t(-3)); // 读取时返回 ZigZag 编码值 5
    {
        se::BinaryReader fields(packet.data());
        fields.skip(1);
        example::check(fields.pos() == 1, "跳过固定前缀");
        const auto idField = fields.readField();
        const auto ignored = fields.readFieldHeader();
        example::check(fields.skipFieldPayload(ignored, 1024), "按长度限制跳过未知字段");
        const auto wide = fields.readField();
        const auto signedField = fields.readField();
        example::check(idField.tag == 3 && idField.type == se::WireType::Fixed32 &&
                       idField.varint == 0x12345678 && ignored.tag == 99 &&
                       wide.tag == 4 && wide.type == se::WireType::Fixed64 &&
                       wide.varint == 0x0100000000000001ULL && signedField.tag == 5 &&
                       signedField.type == se::WireType::Varint &&
                       se::BinaryReader::decodeZigZag(signedField.varint) == -3 && !fields.fail() && fields.remaining() == 0,
                       "读取固定宽度、忽略未知标签、读取有符号 TLV");
    }
    packet.clear(); // Reader 不再引用数据后方可复用 Writer
    packet.writeBytes(id, sizeof(id));
    example::check(packet.size() == 1 + sizeof(id), "复用缓冲区及字节串长度前缀");
    return 0;
}
catch (const std::exception& error)
{
    return example::fail(error);
}
