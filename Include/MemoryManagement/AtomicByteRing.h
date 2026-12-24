#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace LSX_LIB {
namespace Memory {

/// 无锁单生产者 / 单消费者（SPSC）固定容量字节环形缓冲。
/// 零堆分配、兼容 -fno-exceptions -fno-rtti，使用 C++17 acquire/release 内存序。
/// 仅限一个线程/上下文写入、另一个线程/上下文读取；reset() 须在无并发读写时调用。
template<std::size_t Capacity>
class AtomicByteRing
{
    static_assert(Capacity > 0, "AtomicByteRing capacity must be nonzero");
    static constexpr std::size_t kSlots = Capacity + 1;

public:
    using byte = std::uint8_t;
    struct Span { byte* data = nullptr; std::size_t size = 0; };
    struct ConstSpan { const byte* data = nullptr; std::size_t size = 0; };

    static constexpr std::size_t capacity() noexcept { return Capacity; }

    std::size_t size() const noexcept
    {
        const auto h = head_.load(std::memory_order_acquire);
        const auto t = tail_.load(std::memory_order_acquire);
        return t >= h ? (t - h) : (kSlots - h + t);
    }

    std::size_t available() const noexcept { return Capacity - size(); }
    bool empty() const noexcept { return size() == 0; }
    bool full() const noexcept { return size() == Capacity; }

    /// 仅在确认无并发读写时调用。
    void reset() noexcept
    {
        head_.store(0, std::memory_order_relaxed);
        tail_.store(0, std::memory_order_relaxed);
    }

    /// 生产者：返回连续可写区间，写入后调用 commit(n)。
    Span writeSpan() noexcept
    {
        const auto t = tail_.load(std::memory_order_relaxed);
        const auto h = head_.load(std::memory_order_acquire);
        const auto free_space = h > t ? (h - t - 1) : (Capacity - (t - h));
        if (!free_space) return {nullptr, 0};
        const auto contig = (h > t) ? (h - t - 1) : (kSlots - t - (h == 0 ? 1 : 0));
        return {buffer_ + t, free_space < contig ? free_space : contig};
    }

    std::size_t commit(std::size_t count) noexcept
    {
        const auto t = tail_.load(std::memory_order_relaxed);
        const auto h = head_.load(std::memory_order_acquire);
        const auto free_space = h > t ? (h - t - 1) : (Capacity - (t - h));
        const auto n = count < free_space ? count : free_space;
        const auto next = (t + n >= kSlots) ? (t + n - kSlots) : (t + n);
        tail_.store(next, std::memory_order_release);
        return n;
    }

    /// 消费者：返回连续可读区间，读取后调用 consume(n)。
    ConstSpan readSpan() const noexcept
    {
        const auto h = head_.load(std::memory_order_relaxed);
        const auto t = tail_.load(std::memory_order_acquire);
        if (h == t) return {nullptr, 0};
        const auto contig = t > h ? (t - h) : (kSlots - h);
        return {buffer_ + h, contig};
    }

    std::size_t consume(std::size_t count) noexcept
    {
        const auto h = head_.load(std::memory_order_relaxed);
        const auto t = tail_.load(std::memory_order_acquire);
        const auto used = t >= h ? (t - h) : (kSlots - h + t);
        const auto n = count < used ? count : used;
        const auto next = (h + n >= kSlots) ? (h + n - kSlots) : (h + n);
        head_.store(next, std::memory_order_release);
        return n;
    }

    std::size_t write(const byte* input, std::size_t count) noexcept
    {
        if (!input || !count) return 0;
        const auto t = tail_.load(std::memory_order_relaxed);
        const auto h = head_.load(std::memory_order_acquire);
        const auto free_space = h > t ? (h - t - 1) : (Capacity - (t - h));
        const auto n = count < free_space ? count : free_space;
        if (!n) return 0;
        const auto to_end = kSlots - t;
        const auto first = n < to_end ? n : to_end;
        std::memcpy(buffer_ + t, input, first);
        if (n > first) std::memcpy(buffer_, input + first, n - first);
        const auto next = (t + n >= kSlots) ? (t + n - kSlots) : (t + n);
        tail_.store(next, std::memory_order_release);
        return n;
    }

    std::size_t peek(byte* output, std::size_t count) const noexcept
    {
        if (!output || !count) return 0;
        const auto h = head_.load(std::memory_order_relaxed);
        const auto t = tail_.load(std::memory_order_acquire);
        const auto used = t >= h ? (t - h) : (kSlots - h + t);
        const auto n = count < used ? count : used;
        if (!n) return 0;
        const auto to_end = kSlots - h;
        const auto first = n < to_end ? n : to_end;
        std::memcpy(output, buffer_ + h, first);
        if (n > first) std::memcpy(output + first, buffer_, n - first);
        return n;
    }

    std::size_t skip(std::size_t count) noexcept { return consume(count); }

    std::size_t read(byte* output, std::size_t count) noexcept
    {
        const auto n = peek(output, count);
        if (n) (void)consume(n);
        return n;
    }

    bool push(byte value) noexcept { return write(&value, 1) == 1; }
    bool pop(byte& out) noexcept { return read(&out, 1) == 1; }

private:
    byte buffer_[kSlots]{};
    std::atomic<std::size_t> head_{0};
    std::atomic<std::size_t> tail_{0};
};

} // namespace Memory
} // namespace LSX_LIB
