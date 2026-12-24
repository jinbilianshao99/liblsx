/**
 * @file Timer.cpp
 * @brief Timer 模块实现
 */
#include "Timer/Timer.h"

#include <algorithm>
#include <iostream>

namespace LSX_LIB {
namespace Timer {

namespace {

// 多个轮共享同一序列。仅分配数字，不发布队列数据，因此不需要跨轮同步内存。
TimerId allocateTimerId() noexcept
{
    static std::atomic<std::uint64_t> next{1};
    auto id = next.load(std::memory_order_relaxed);
    while (id != 0)
    {
        if (next.compare_exchange_weak(id, id + 1, std::memory_order_relaxed))
            return TimerId{id};
    }
    return {}; // 用尽后停在 0，不能回绕重用旧句柄。
}

} // namespace

// ---------- TimerWheel ----------

TimerWheel::~TimerWheel()
{
    shutdown();
    if (current_control_ == control_.get() && worker_.joinable()) worker_.detach();
}

void TimerWheel::start()
{
    std::lock_guard<std::mutex> lk(control_->mtx_);
    if (control_->running_.load() || control_->shutdown_requested_)
        return;
    worker_ = std::thread([control = control_] {
        current_control_ = control.get();
        workerLoop(*control);
        current_control_ = nullptr;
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
    if (current_control_ == control_.get())
        return;
    std::lock_guard<std::mutex> lock(join_mutex_);
    if (worker_.joinable())
        worker_.join();
}

TimerId TimerWheel::insert(std::int64_t delay_ms, std::int64_t interval_ms, Callback func, bool fixed_rate)
{
    const auto now = Clock::now();
    if (!func || delay_ms < 0 ||
        delay_ms > std::chrono::duration_cast<std::chrono::milliseconds>(TimePoint::max() - now).count())
        return {};
    // 注册失败时也必须在解锁后才析构用户闭包。
    auto callback = std::make_shared<Callback>(std::move(func));
    std::lock_guard<std::mutex> lock(control_->mtx_);
    if (!control_->running_) return {};
    const TimerId id = allocateTimerId();
    if (!id.isValid()) return {};
    const auto entry = control_->queue_.emplace(now + std::chrono::milliseconds(delay_ms),
                                                Entry{id, interval_ms, callback, fixed_rate});
    try
    {
        control_->alive_.emplace(id.value, entry);
    }
    catch (...)
    {
        control_->queue_.erase(entry);
        throw;
    }
    if (entry == control_->queue_.begin()) control_->cv_.notify_one();
    return id;
}

TimerId TimerWheel::scheduleOnce(std::int64_t delay_ms, Callback func)
{
    return insert(delay_ms, 0, std::move(func), false);
}

TimerId TimerWheel::schedulePeriodic(std::int64_t interval_ms, Callback func)
{
    if (interval_ms <= 0) return {};
    return insert(interval_ms, interval_ms, std::move(func), false);
}

TimerId TimerWheel::scheduleFixedRate(std::int64_t interval_ms, Callback func)
{
    if (interval_ms <= 0) return {};
    return insert(interval_ms, interval_ms, std::move(func), true);
}

void TimerWheel::cancelAll()
{
    decltype(control_->queue_) pending;
    {
        std::lock_guard<std::mutex> lock(control_->mtx_);
        control_->queue_.swap(pending);
        control_->alive_.clear();
    }
    control_->cv_.notify_all();
    // pending 在锁外析构，捕获对象可安全重入查询。
}

bool TimerWheel::cancel(TimerId id)
{
    std::shared_ptr<Callback> retired;
    bool earliest = false;
    {
        std::lock_guard<std::mutex> lock(control_->mtx_);
        const auto it = control_->alive_.find(id.value);
        if (it == control_->alive_.end()) return false;
        earliest = it->second == control_->queue_.begin();
        retired = std::move(it->second->second.func);
        control_->queue_.erase(it->second);
        control_->alive_.erase(it);
    }
    if (earliest) control_->cv_.notify_one();
    return true; // 锁外释放：捕获对象析构时可以再次操作定时器。
}

bool TimerWheel::isActive(TimerId id) const
{
    if (!id.isValid())
    {
        return false;
    }
    std::lock_guard<std::mutex> lk(control_->mtx_);
    return control_->alive_.count(id.value) != 0;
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

        const auto first = control.queue_.begin();
        const auto deadline = first->first; // wait_until 期间队列节点可能被取消。
        const auto now = Clock::now();
        if (now < deadline)
        {
            control.cv_.wait_until(lk, std::min(deadline, now + std::chrono::hours(24)));
            continue; // 新增、取消、关闭或虚假唤醒后都重新查找队首。
        }

        auto func = first->second.func;
        const auto interval = first->second.interval_ms;
        const bool fixed_rate = first->second.fixed_rate;
        const auto index = control.alive_.find(first->second.id.value);
        if (interval > 0 &&
            interval <= std::chrono::duration_cast<std::chrono::milliseconds>(TimePoint::max() - now).count())
        {
            // 复用节点和闭包，不复制用户对象；回调内仍可通过 id 取消下一次。
            auto node = control.queue_.extract(first);
            const auto period = std::chrono::milliseconds(interval);
            if (fixed_rate)
            {
                const auto base = (deadline <= TimePoint::max() - period) ? (deadline + period) : TimePoint::max();
                // 落后超过一个周期时限幅追赶，防止系统休眠/卡顿后触发风暴。
                node.key() = (now - base > period) ? (now + period) : base;
            }
            else
            {
                node.key() = now + period;
            }
            index->second = control.queue_.insert(std::move(node));
        }
        else
        {
            control.alive_.erase(index);
            control.queue_.erase(first);
        }

        lk.unlock();
        try
        {
            (*func)();
        }
        catch (const std::exception& error)
        {
            std::cerr << "[LIBLSX] Timer callback failed: " << error.what() << '\n';
        }
        catch (...)
        {
            std::cerr << "[LIBLSX] Timer callback failed\n";
        }
        func.reset();
        lk.lock();
    }
}

} // namespace Timer
} // namespace LSX_LIB
