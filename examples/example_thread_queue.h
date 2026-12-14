#pragma once

#include "Thread/ICommunicator.h"

#include <condition_variable>
#include <functional>
#include <iostream>
#include <memory>
#include <mutex>
#include <queue>
#include <string>
#include <utility>

namespace example {

// 单接收线程示例，非库的内置通信器。关闭后拒收新消息，已入队的按顺序处理。
class SimpleQueueCommunicator final : public LSX_LIB::Thread::ICommunicator {
    using Handler = std::function<void(const std::string&)>;

    std::mutex mutex_;
    std::condition_variable ready_;
    std::queue<std::string> messages_;
    std::shared_ptr<const Handler> handler_;
    bool closed_ = false;

public:
    void registerHandler(Handler handler) override {
        auto next = std::make_shared<const Handler>(std::move(handler));
        std::lock_guard<std::mutex> lock(mutex_);
        handler_.swap(next); // 旧回调在解锁后析构。
    }

    void postMessage(const std::string& message) override {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (closed_) return;
            messages_.push(message);
        }
        ready_.notify_one();
    }

    void close() {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            closed_ = true;
        }
        ready_.notify_all(); // 队列为空时也能唤醒接收线程。
    }

    void receive() {
        for (;;) {
            std::string message;
            std::shared_ptr<const Handler> handler;
            {
                std::unique_lock<std::mutex> lock(mutex_);
                ready_.wait(lock, [this] { return closed_ || !messages_.empty(); });
                if (messages_.empty()) return; // 已关闭且排空。
                message = std::move(messages_.front());
                messages_.pop();
                handler = handler_;
            }
            // 用户回调不占队列锁，即使回调再次投递消息也不会自锁。
            try {
                if (handler && *handler) (*handler)(message);
            } catch (...) {
                std::cerr << "消息处理失败，继续接收后续消息。\n";
            }
        }
    }
};

} // namespace example
