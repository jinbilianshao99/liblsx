// 不需要串口设备、动态内存或外部库：在一个模拟接收队列中拼出一个报文。
#include "example_check.h"
#include "MemoryManagement/ByteRing.h"
#include "Serialize/Endian.h"

int main() try
{
    using namespace LSX_LIB;
    Memory::ByteRing<8> rx;
    std::uint8_t packet[6]{};
    example::check(Serialize::writeBE(packet, 2, std::uint16_t{4}), "写网络序长度");
    example::check(Serialize::writeLE(packet + 2, 4, std::uint32_t{0x12345678}), "写小端样本");
    example::check(rx.tryWrite(packet, 3), "第一次串口接收");
    std::uint8_t frame[6]{};
    example::check(!rx.tryRead(frame, 6) && rx.size() == 3, "半包不消费");
    example::check(rx.tryWrite(packet + 3, 3), "第二次串口接收");
    std::uint16_t size{};
    example::check(rx.peek(frame, 2) == 2 && Serialize::readBE(frame, 2, size) && size == 4,
                   "检查报文长度");
    example::check(rx.tryRead(frame, 2 + size), "读取完整报文");
    std::uint32_t sample{};
    example::check(Serialize::readLE(frame + 2, size, sample) && sample == 0x12345678 && rx.empty(),
                   "解析样本");
    std::cout << "length=" << size << " sample=0x" << std::hex << sample << '\n';
    return 0;
}
catch (const std::exception& e) { return example::fail(e); }
