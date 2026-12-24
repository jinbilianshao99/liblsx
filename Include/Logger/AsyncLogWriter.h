#pragma once

#include "LogWriter.h"

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

namespace LSX_LIB {
namespace Logger {

/**
 * @brief 异步日志输出器：后台线程批量消费队列并写入下游 LogWriter。
 * @details 支持有界队列溢出策略（Block / DropNewest）、严格 Flush 屏障与析构排空。
 */
class AsyncLogWriter : public LogWriter {
public:
    enum class OverflowPolicy {
        Block,
        DropNewest
    };

    explicit AsyncLogWriter(std::unique_ptr<LogWriter> sink,
                              std::size_t queueCapacity = 4096,
                              OverflowPolicy policy = OverflowPolicy::DropNewest)
        : sink_(std::move(sink)),
          capacity_(queueCapacity > 0 ? queueCapacity : 1),
          policy_(policy) {
        if (sink_) {
            worker_ = std::thread([this] { workerLoop(); });
        }
    }

    ~AsyncLogWriter() noexcept override {
        try {
            {
                std::lock_guard<std::mutex> lock(mutex_);
                stopping_ = true;
            }
            cv_not_empty_.notify_all();
            cv_not_full_.notify_all();
            if (worker_.joinable()) {
                worker_.join();
            }
            if (sink_) {
                sink_->Flush();
            }
        } catch (...) {
            // 析构函数不可抛出异常
        }
    }

    AsyncLogWriter(const AsyncLogWriter&) = delete;
    AsyncLogWriter& operator=(const AsyncLogWriter&) = delete;

    void Write(const std::string& text) override {
        if (!sink_) return;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            if (stopping_) return;
            if (queue_.size() >= capacity_) {
                if (policy_ == OverflowPolicy::DropNewest) {
                    dropped_.fetch_add(1, std::memory_order_relaxed);
                    return;
                }
                cv_not_full_.wait(lock, [this] {
                    return stopping_ || queue_.size() < capacity_;
                });
                if (stopping_) return;
            }
            queue_.push_back(Item{text, ++enqueued_seq_, false});
        }
        cv_not_empty_.notify_one();
    }

    void Flush() override {
        if (!sink_) return;
        std::uint64_t target = 0;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (stopping_) {
                return;
            }
            target = ++enqueued_seq_;
            queue_.push_back(Item{{}, target, true});
        }
        cv_not_empty_.notify_one();
        std::unique_lock<std::mutex> lock(mutex_);
        cv_flushed_.wait(lock, [this, target] {
            return processed_seq_ >= target || worker_done_;
        });
    }

    std::uint64_t DroppedCount() const noexcept {
        return dropped_.load(std::memory_order_relaxed);
    }

private:
    struct Item {
        std::string text;
        std::uint64_t seq = 0;
        bool is_flush = false;
    };

    void workerLoop() {
        while (true) {
            Item item;
            {
                std::unique_lock<std::mutex> lock(mutex_);
                cv_not_empty_.wait(lock, [this] {
                    return stopping_ || !queue_.empty();
                });
                if (queue_.empty() && stopping_) {
                    worker_done_ = true;
                    cv_flushed_.notify_all();
                    return;
                }
                item = std::move(queue_.front());
                queue_.pop_front();
                cv_not_full_.notify_one();
            }

            try {
                if (item.is_flush) {
                    sink_->Flush();
                } else {
                    sink_->Write(item.text);
                }
            } catch (...) {
                // 下游写入器异常不得终止后台日志线程
            }

            {
                std::lock_guard<std::mutex> lock(mutex_);
                if (item.seq > processed_seq_) {
                    processed_seq_ = item.seq;
                }
            }
            if (item.is_flush) {
                cv_flushed_.notify_all();
            }
        }
    }

    std::unique_ptr<LogWriter> sink_;
    const std::size_t capacity_;
    const OverflowPolicy policy_;
    std::mutex mutex_;
    std::condition_variable cv_not_empty_;
    std::condition_variable cv_not_full_;
    std::condition_variable cv_flushed_;
    std::deque<Item> queue_;
    std::uint64_t enqueued_seq_ = 0;
    std::uint64_t processed_seq_ = 0;
    bool stopping_ = false;
    bool worker_done_ = false;
    std::atomic<std::uint64_t> dropped_{0};
    std::thread worker_;
};

} // namespace Logger
} // namespace LSX_LIB
