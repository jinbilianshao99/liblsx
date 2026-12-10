/**
 * @file Timer.cpp
 * @brief Timer 模块实现
 */
#include "Timer/Timer.h"

#include <algorithm>
#include <iostream>

namespace LSX_LIB {
namespace Timer {

// ---------- TimerWheel ----------

TimerWheel::~TimerWheel()
{
    shutdown();
    if (current_wheel_ == this && worker_.joinable()) worker_.detach();
}

void TimerWheel::start()
{
    std::lock_guard<std::mutex> lk(control_->mtx_);
    if (control_->running_.load() || control_->shutdown_requested_)
        return;
    worker_ = std::thread([identity = this, control = control_] {
        current_wheel_ = identity;
        workerLoop(*control);
    });
    control_->running_.store(true);
}

void TimerWheel::shutdown()
{
    decltype(control_->queue_) pending;
    {
        std::lock_guard<std::mutex> lock(control_->mtx_);
        control_->shutdown_requested_ = true;
        control_->running_.store(false);
        control_->queue_.swap(pending);
        control_->alive_.clear();
    }
    control_->cv_.notify_all();
    if (current_wheel_ == this)
        return;
    std::lock_guard<std::mutex> lock(join_mutex_);
    if (worker_.joinable())
        worker_.join();
}

TimerId TimerWheel::insert(Entry entry)
{
    std::lock_guard<std::mutex> lk(control_->mtx_);
    if (!control_->running_.load())
    {
        return TimerId{};  // shutdown 后不再接受新定时器
    }
    const TimerId id{control_->next_id_++};
    entry.id = id;
    control_->alive_[id.value] = true;
    control_->queue_.push(std::move(entry));
    control_->cv_.notify_one();  // 新任务可能比当前等待期限更早
    return id;
}

TimerId TimerWheel::scheduleOnce(std::int64_t delay_ms, Callback func)
{
    if (!func || delay_ms < 0)
    {
        return TimerId{};
    }
    Entry e;
    e.deadline = Clock::now() + std::chrono::milliseconds(delay_ms);
    e.interval_ms = 0;
    e.func = std::move(func);
    return insert(std::move(e));
}

TimerId TimerWheel::schedulePeriodic(std::int64_t interval_ms, Callback func)
{
    if (!func || interval_ms <= 0)
    {
        return TimerId{};
    }
    Entry e;
    e.deadline = Clock::now() + std::chrono::milliseconds(interval_ms);
    e.interval_ms = interval_ms;
    e.func = std::move(func);
    return insert(std::move(e));
}

bool TimerWheel::cancel(TimerId id)
{
    if (!id.isValid())
    {
        return false;
    }
    std::lock_guard<std::mutex> lk(control_->mtx_);
    auto it = control_->alive_.find(id.value);
    if (it == control_->alive_.end() || !it->second)
    {
        return false;  // 已触发或不存在
    }
    control_->alive_.erase(it);
    // 堆中对应 Entry 惰性清除：workerLoop 弹出时核对 control_->alive_
    control_->cv_.notify_one();
    return true;
}

bool TimerWheel::isActive(TimerId id) const
{
    if (!id.isValid())
    {
        return false;
    }
    std::lock_guard<std::mutex> lk(control_->mtx_);
    auto it = control_->alive_.find(id.value);
    return it != control_->alive_.end() && it->second;
}

std::size_t TimerWheel::size() const
{
    std::lock_guard<std::mutex> lk(control_->mtx_);
    return control_->alive_.size();
}

void TimerWheel::workerLoop(Control& control)
{
    std::unique_lock<std::mutex> lk(control.mtx_);
    while (control.running_.load())
    {
        if (control.queue_.empty())
        {
            // 无任务：挂起等待新任务或 shutdown
            control.cv_.wait(lk, [&control] { return !control.running_.load() || !control.queue_.empty(); });
            continue;
        }

        const TimePoint next_deadline = control.queue_.top().deadline;
        // 等到最近到期时间，或有新任务/取消/shutdown 打断
        control.cv_.wait_until(lk, next_deadline, [&control, next_deadline] {
            return !control.running_.load() ||
                   (!control.queue_.empty() && control.queue_.top().deadline < next_deadline);
        });

        if (!control.running_.load())
        {
            break;
        }

        const auto now = Clock::now();
        // 触发所有已到期且未被取消的定时器
        while (!control.queue_.empty() && control.queue_.top().deadline <= now)
        {
            Entry e = const_cast<Entry&&>(control.queue_.top());
            control.queue_.pop();

            auto it = control.alive_.find(e.id.value);
            if (it == control.alive_.end() || !it->second)
            {
                continue;  // 已取消，惰性跳过
            }

            if (e.interval_ms > 0)
            {
                // 周期任务：重新登记下一次到期（在释放锁执行回调之前完成，
                // 保证回调里 cancel 自己后不再重排）
                Entry next = e;
                next.deadline = now + std::chrono::milliseconds(e.interval_ms);
                control.queue_.push(std::move(next));
            }
            else
            {
                control.alive_.erase(it);
            }

            // 解锁执行回调（回调中允许调用 cancel/schedule 等公开方法）
            Callback func = std::move(e.func);
            lk.unlock();
            try
            {
                func();
            }
            catch (const std::exception& error)
            {
                std::cerr << "[LIBLSX] Timer callback failed: " << error.what() << '\n';
            }
            catch (...)
            {
                std::cerr << "[LIBLSX] Timer callback failed\n";
            }
            // 回调捕获对象的析构也在锁外执行。
            func = {};
            lk.lock();
        }
    }
}

} // namespace Timer
} // namespace LSX_LIB
