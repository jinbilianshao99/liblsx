#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace LSX_LIB {
namespace Memory {

/// 固定容量字节 FIFO。对象内存即全部存储空间，无堆分配、无锁、无隐式覆盖。
/// 多线程或中断共享时必须由调用方同步。传入区间不得与对象本身重叠。
template<std::size_t Capacity>
class ByteRing
{
    static_assert(Capacity > 0, "ByteRing capacity must be nonzero");

public:
    using byte = std::uint8_t;
    struct Span { byte* data = nullptr; std::size_t size = 0; };
    struct ConstSpan { const byte* data = nullptr; std::size_t size = 0; };

    static constexpr std::size_t capacity() noexcept { return Capacity; }
    std::size_t size() const noexcept { return used_; }
    std::size_t freeSpace() const noexcept { return Capacity - used_; }
    bool empty() const noexcept { return used_ == 0; }
    bool full() const noexcept { return used_ == Capacity; }
    void clear() noexcept { head_ = used_ = 0; } // 不擦除底层存储

    /// 返回队尾连续可写区间（用于 DMA / read() 直写），随后调用 commit(n) 提交。
    Span writeSpan() noexcept
    {
        const auto space = freeSpace();
        if (!space) return {nullptr, 0};
        const auto tail = advance(head_, used_);
        const auto contig = Capacity - tail;
        return {storage_.data() + tail, space < contig ? space : contig};
    }

    std::size_t commit(std::size_t count) noexcept
    {
        const auto span = writeSpan();
        const auto n = count < span.size ? count : span.size;
        used_ += n;
        return n;
    }

    /// 返回队首连续可读区间（用于 zero-copy 解析 / write() 直读），随后调用 consume(n) 释放。
    ConstSpan readSpan() const noexcept
    {
        if (!used_) return {nullptr, 0};
        const auto contig = Capacity - head_;
        return {storage_.data() + head_, used_ < contig ? used_ : contig};
    }

    std::size_t consume(std::size_t count) noexcept
    {
        const auto span = readSpan();
        const auto n = count < span.size ? count : span.size;
        head_ = advance(head_, n);
        used_ -= n;
        return n;
    }

    /// 尽可能写入；返回实际字节数。空指针不改变队列。
    std::size_t write(const byte* input, std::size_t count) noexcept
    {
        const auto n = count < freeSpace() ? count : freeSpace();
        if (!input || !n) return 0;
        const auto tail = advance(head_, used_);
        const auto first = n < Capacity - tail ? n : Capacity - tail;
        std::memcpy(storage_.data() + tail, input, first);
        if (n > first) std::memcpy(storage_.data(), input + first, n - first);
        used_ += n;
        return n;
    }

    /// 从相对队首 offset 字节处查看，不消费。偏移超出有效数据时返回 0。
    std::size_t peek(byte* output, std::size_t count, std::size_t offset = 0) const noexcept
    {
        if (!output || !count || offset >= used_) return 0;
        const auto n = count < used_ - offset ? count : used_ - offset;
        const auto pos = advance(head_, offset);
        const auto first = n < Capacity - pos ? n : Capacity - pos;
        std::memcpy(output, storage_.data() + pos, first);
        if (n > first) std::memcpy(output + first, storage_.data(), n - first);
        return n;
    }

    std::size_t discard(std::size_t count) noexcept
    {
        const auto n = count < used_ ? count : used_;
        head_ = advance(head_, n);
        used_ -= n;
        return n;
    }

    std::size_t read(byte* output, std::size_t count) noexcept
    {
        return discard(peek(output, count));
    }

    /// 整块操作：长度不足或非零长度的空指针返回 false，不修改队列及输出。
    bool tryWrite(const byte* input, std::size_t count) noexcept
    {
        return count <= freeSpace() && write(input, count) == count;
    }

    bool tryRead(byte* output, std::size_t count) noexcept
    {
        return count <= used_ && read(output, count) == count;
    }

private:
    // pos < Capacity 且 delta <= Capacity；不依赖 2 的幂，不计算可能溢出的和。
    static constexpr std::size_t advance(std::size_t pos, std::size_t delta) noexcept
    {
        return delta >= Capacity - pos ? delta - (Capacity - pos) : pos + delta;
    }

    std::array<byte, Capacity> storage_{};
    std::size_t head_ = 0;
    std::size_t used_ = 0;
};

} // namespace Memory
} // namespace LSX_LIB
