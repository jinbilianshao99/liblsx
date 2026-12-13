#pragma once

#include "Result/Result.h"

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <deque>
#include <mutex>
#include <stdexcept>
#include <type_traits>
#include <utility>

namespace LSX_LIB::Channel {

/// 有界 FIFO 通道，支持多个生产者和消费者。
/// 关闭后禁止发送，已有消息仍可读取。销毁前须关闭通道并等待所有调用结束。
/// try 不等待队列状态；Until 限制条件等待。二者仍可能等待内部互斥锁，非硬实时。
/// 元素的构造、移动和析构可能在持锁时执行，元素操作不得重入同一通道。
template <typename T>
class Channel
{
    static_assert(std::is_nothrow_move_constructible_v<T>,
                  "Channel messages must be nothrow move constructible");

public:
    enum class Error { WouldBlock, Timeout, Closed };
    using SendResult = Result::Result<void, Error>;
    using ReceiveResult = Result::Result<T, Error>;
    using Clock = std::chrono::steady_clock;

    explicit Channel(std::size_t capacity) : capacity_(capacity)
    {
        if (capacity == 0)
            throw std::invalid_argument("Channel capacity must be positive");
    }

    Channel(const Channel&) = delete;
    Channel& operator=(const Channel&) = delete;

    /// 满时等待空位。关闭或等待失败时，通道不会从参数移动。
    template <typename U>
    [[nodiscard]] SendResult send(U&& value)
    {
        std::unique_lock<std::mutex> lock(mutex_);
        writable_.wait(lock, [this] { return canSend(); });
        return enqueue(lock, std::forward<U>(value));
    }

    template <typename U>
    [[nodiscard]] SendResult trySend(U&& value)
    {
        std::unique_lock<std::mutex> lock(mutex_);
        if (!canSend())
            return Result::Err(Error::WouldBlock);
        return enqueue(lock, std::forward<U>(value));
    }

    /// 截止时仍无法发送则返回 Timeout。已就绪的操作可立即完成。
    template <typename U>
    [[nodiscard]] SendResult sendUntil(Clock::time_point deadline, U&& value)
    {
        std::unique_lock<std::mutex> lock(mutex_);
        if (!writable_.wait_until(lock, deadline, [this] { return canSend(); }))
            return Result::Err(Error::Timeout);
        return enqueue(lock, std::forward<U>(value));
    }

    [[nodiscard]] ReceiveResult receive()
    {
        std::unique_lock<std::mutex> lock(mutex_);
        readable_.wait(lock, [this] { return canReceive(); });
        return dequeue(lock);
    }

    [[nodiscard]] ReceiveResult tryReceive()
    {
        std::unique_lock<std::mutex> lock(mutex_);
        if (!canReceive())
            return Result::Err(Error::WouldBlock);
        return dequeue(lock);
    }

    [[nodiscard]] ReceiveResult receiveUntil(Clock::time_point deadline)
    {
        std::unique_lock<std::mutex> lock(mutex_);
        if (!readable_.wait_until(lock, deadline, [this] { return canReceive(); }))
            return Result::Err(Error::Timeout);
        return dequeue(lock);
    }

    /// 停止接收新消息，唤醒所有等待发送或接收的线程，可重复调用。
    void close()
    {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            closed_ = true;
        }
        readable_.notify_all();
        writable_.notify_all();
    }

private:
    // 调用方持锁。关闭也会让等待线程醒来并处理剩余消息或返回 Closed。
    bool canSend() const { return closed_ || messages_.size() < capacity_; }
    bool canReceive() const { return closed_ || !messages_.empty(); }

    template <typename U>
    SendResult enqueue(std::unique_lock<std::mutex>& lock, U&& value)
    {
        if (closed_)
            return Result::Err(Error::Closed);

        try
        {
            messages_.emplace_back(std::forward<U>(value));
        }
        catch (...)
        {
            // 构造失败时空位仍可用，唤醒其他等待发送的线程。
            lock.unlock();
            writable_.notify_one();
            throw;
        }

        lock.unlock();
        readable_.notify_one();
        return {};
    }

    ReceiveResult dequeue(std::unique_lock<std::mutex>& lock)
    {
        if (messages_.empty())
            return Result::Err(Error::Closed);

        ReceiveResult received(std::in_place, std::move(messages_.front()));
        messages_.pop_front();
        lock.unlock();
        writable_.notify_one();
        return received;
    }

    const std::size_t capacity_;
    std::mutex mutex_;
    std::condition_variable readable_;
    std::condition_variable writable_;
    std::deque<T> messages_;
    bool closed_ = false;
};

} // namespace LSX_LIB::Channel
