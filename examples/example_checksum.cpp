/**
 * @file example_checksum.cpp
 * @brief LIBLSX Checksum 模块使用示例
 *
 * 演示内容：
 *   CRC8 / CRC16-Modbus / CRC16-CCITT-FALSE / CRC32（增量式），
 *   以及 sum8 / sum8Complement / xor8 / fletcher16 简单校验。
 *
 * 关键点：
 *   - CRC 类提供增量式接口，适合流式帧校验；简单校验函数一次性计算。
 *   - 类形式（Crc32 等）实例内含状态，多线程各持各的实例；
 *     或直接用静态 calc() 一次性计算。
 *   - 计算表为 constexpr 生成，无运行时初始化开销、无动态分配。
 */

#include "example_check.h"

#include "Checksum/Checksum.h"

#include <cstdint>
#include <iostream>

namespace ck = LSX_LIB::Checksum;

// 同一实例可用于多帧，帧间必须 reset；空片段不改变状态。
template<class Crc>
static void verifyStream(const std::uint8_t* data, std::size_t len)
{
    Crc state;
    const auto initial = state.value();
    state.update(data, len / 2);
    state.update(nullptr, 0);
    state.update(data + len / 2, len - len / 2);
    example::check(state.value() == Crc::calc(data, len), "分段计算与一次性 CRC 相同");
    state.reset();
    example::check(state.value() == initial, "重置到协议规定的初值");
    state.update(data, len);
    example::check(state.value() == Crc::calc(data, len), "同一实例开始下一帧");
}

int main() try
{
    std::cout << "===== Checksum 校验算法示例 =====\n";

    // 待校验数据
    const std::uint8_t data[] = {0x31, 0x32, 0x33, 0x34, 0x35, 0x36, 0x37, 0x38, 0x39}; // "123456789"
    const std::size_t len = sizeof(data);

    // ---- 1) 一次性计算（静态 calc）----
    std::cout << "  CRC8          = 0x" << std::hex
              << static_cast<int>(ck::Crc8::calc(data, len)) << std::dec << "\n";
    std::cout << "  CRC16-Modbus  = 0x" << std::hex
              << ck::Crc16Modbus::calc(data, len) << std::dec << "\n";
    std::cout << "  CRC16-CCITT   = 0x" << std::hex
              << ck::Crc16CcittFalse::calc(data, len) << std::dec << "\n";
    std::cout << "  CRC32         = 0x" << std::hex
              << ck::Crc32::calc(data, len) << std::dec << "\n";
    std::cout << "  sum8          = 0x" << std::hex
              << static_cast<int>(ck::sum8(data, len)) << std::dec << "\n";
    std::cout << "  xor8          = 0x" << std::hex
              << static_cast<int>(ck::xor8(data, len)) << std::dec << "\n";
    std::cout << "  fletcher16    = 0x" << std::hex
              << ck::fletcher16(data, len) << std::dec << "\n";

    // ---- 2) 增量式：分段喂数据，结果与一次性一致 ----
    ck::Crc32 crc;
    crc.update(data, 2);          // 先喂前 2 字节
    crc.update(data + 2, len - 2); // 再喂剩余字节
    std::cout << "  CRC32 分段喂入 = 0x" << std::hex << crc.value() << std::dec;
    std::cout << "（应与上面一次性结果一致）\n";

    // ---- 3) Modbus 帧字节序：线上低字节在前 ----
    ck::Crc16Modbus mb;
    mb.update(data, len);
    const auto wire = mb.wireBytes();
    std::cout << "  Modbus 线上低字节在前 = " << std::hex
              << static_cast<int>(wire[0]) << " " << static_cast<int>(wire[1]);
    example::check(wire[0] == 0x37 && wire[1] == 0x4B, "Modbus 线上字节");
    const auto checkCrc8 = [](const std::uint8_t* d, std::size_t n) {
        if (n == 0) return false;
        return ck::Crc8::calc(d, n - 1) == d[n - 1];
    };
    const std::uint8_t crcOnly[] = {0};
    const std::uint8_t withPayload[] = {1, 2, 3, 0x48};
    example::check(!checkCrc8(nullptr, 0) && checkCrc8(crcOnly, sizeof(crcOnly))
                   && checkCrc8(withPayload, sizeof(withPayload)), "CRC8 帧校验语义");
    std::cout << std::dec << "\n";

    example::check(ck::Crc8::calc(data, len) == 0xF4, "CRC8 标准向量");
    example::check(ck::Crc16Modbus::calc(data, len) == 0x4B37 && mb.littleEndian() == 0x374B,
                   "Modbus CRC 与字节交换");
    example::check(ck::Crc16CcittFalse::calc(data, len) == 0x29B1, "CCITT-FALSE 标准向量");
    example::check(crc.value() == 0xCBF43926 && crc.value() == ck::Crc32::calc(data, len),
                   "CRC32 分段结果");
    verifyStream<ck::Crc8>(data, len);
    verifyStream<ck::Crc16Modbus>(data, len);
    verifyStream<ck::Crc16CcittFalse>(data, len);
    verifyStream<ck::Crc32>(data, len);
    example::check(ck::sum8(data, len) == 0xDD && ck::sum8Complement(data, len) == 0x23 &&
                   ck::xor8(data, len) == 0x31 && ck::fletcher16(data, len) == 0x1EDE,
                   "累加、补码、异或及 Fletcher16 标准向量");
    return 0;
}
catch (const std::exception& error)
{
    return example::fail(error);
}
