/**
 * @file Timer.h
 * @brief LIBLSX 工具库 - 定时器模块
 * @details 提供 LSX_LIB::Timer 命名空间下的定时能力：
 *  - TimerWheel：单工作线程驱动的多定时器管理（一次性 + 周期），支持取消；
 *    相比 Scheduler 的"一任务一线程"模型，成百上千个定时器只占一个线程。
 *  - TimerId：定时器句柄，用于取消与状态查询。
 *  - Stopwatch：基于 steady_clock 的计时工具。
 *  - Deadline：超时判断工具。
 * @author 连思鑫（jinbilianshao）
 * @date 2026-11-10
 * @version 1.0
 *
 * ### 线程安全
 * 所有公开方法均可多线程调用；回调在定时器工作线程中执行，
 * 回调内部不应执行阻塞操作（会拖延同轮其他定时器）。
 *
 * ### 使用示例
 * @code
 * #include "Timer/Timer.h"
 *
 * LSX_LIB::Timer::TimerWheel timers;
 * timers.start();
 *
 * // 一次性：500ms 后触发
 * auto id1 = timers.scheduleOnce(500, []{ do_something(); });
 *
 * // 周期性：每 100ms 触发一次
 * auto id2 = timers.schedulePeriodic(100, []{ tick(); });
 *
 * // 取消
 * timers.cancel(id2);
 *
 * timers.shutdown();
 * @endcode
 */
#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <map>
#include <thread>
#include <unordered_map>
#include <vector>

namespace LSX_LIB {
namespace Timer {

using Clock = std::chrono::steady_clock;
using TimePoint = Clock::time_point;

/// 同一份已加载的 liblsx 中，各 TimerWheel 分配的有效句柄互不重复。
/// 仅在原实例上使用 cancel/isActive；isValid() 只判断非零，不表示任务仍在队列中。
/// 不要自行构造、持久化或跨进程、跨独立库副本传递句柄。
struct TimerId
{
    std::uint64_t value = 0;

    bool isValid() const { return value != 0; }
    bool operator==(const TimerId& o) const { return value == o.value; }
};

/// 供 unordered_map 以 TimerId 为键使用
struct TimerIdHash
{
    std::size_t operator()(const TimerId& id) const
    {
        return std::hash<std::uint64_t>{}(id.value);
    }
};

/**
 * @class TimerWheel
 * @brief 单线程驱动的多定时器管理器
 * @details 内部一个工作线程按最近到期时间睡眠，到期回调依次在同一线程执行。
 * 周期任务触发后自动重排下一次到期。shutdown 后不可复用（析构自动 shutdown）。
 */
class TimerWheel
{
public:
    using Callback = std::function<void()>;

    TimerWheel() = default;
    ~TimerWheel();

    TimerWheel(const TimerWheel&) = delete;
    TimerWheel& operator=(const TimerWheel&) = delete;

    /// 启动工作线程（幂等）
    void start();

    /// 停止并清空待触发定时器。回调内调用只请求停止，外部调用等待线程退出。
    void shutdown();

    /// @brief 一次性定时器：delay_ms 后在定时器线程执行一次 func
    /// @return 定时器句柄；shutdown 后返回无效句柄
    TimerId scheduleOnce(std::int64_t delay_ms, Callback func);

    /// @brief 周期性定时器：每 interval_ms 执行一次（固定延迟，相对本次触发时刻）
    /// @return 定时器句柄；shutdown 后返回无效句柄
    TimerId schedulePeriodic(std::int64_t interval_ms, Callback func);

    /// @brief 固定速率定时器：按绝对节拍累加下次到期时间（抗漂移，落后超一周期时限幅追赶）
    /// @return 定时器句柄；shutdown 后返回无效句柄
    TimerId scheduleFixedRate(std::int64_t interval_ms, Callback func);

    /// @brief 取消待执行的定时器；已取出的回调仍可完成。不会等待运行中的回调。
    bool cancel(TimerId id);

    /// @brief 清空所有待触发的定时器；不中断已在执行的回调。
    void cancelAll();

    /// @brief 是否仍有待触发的任务；false 不代表已经取出的回调已结束。
    bool isActive(TimerId id) const;

    /// @brief 当前待触发的定时器数量
    std::size_t size() const;

    /// @brief 是否仍在调度。false 不代表工作线程已退出；外部 shutdown() 返回才是完成屏障。
    bool isRunning() const { return control_->running_.load(); }

private:
    struct Entry
    {
        TimerId id;
        std::int64_t interval_ms;  // 0 = 一次性
        std::shared_ptr<Callback> func; // 周期任务重复调用同一闭包
        bool fixed_rate = false;   // true = 按理论节拍累加，减少漂移
    };

    struct Control;
    static void workerLoop(Control& control);
    TimerId insert(std::int64_t delay_ms, std::int64_t interval_ms, Callback func, bool fixed_rate = false);

    // 按截止时间排序，加 id 索引以支持立即取消而不保留陈旧队列项。
    using Queue = std::multimap<TimePoint, Entry>;
    struct Control
    {
        mutable std::mutex mtx_;
        std::condition_variable cv_;
        Queue queue_;
        std::unordered_map<std::uint64_t, Queue::iterator> alive_;
        // 兼容旧头文件内联构造器和 isRunning() 的布局；不再按实例分配 ID。
        std::uint64_t next_id_ = 1;
        std::atomic<bool> running_{false};
        bool shutdown_requested_ = false; // 由 mtx_ 保护
    };
    std::shared_ptr<Control> control_ = std::make_shared<Control>();
    std::thread worker_;
    std::mutex join_mutex_;
    inline static thread_local const Control* current_control_ = nullptr;
};

/**
 * @class Stopwatch
 * @brief 基于 steady_clock 的计时工具
 */
class Stopwatch
{
public:
    Stopwatch() : start_(Clock::now().time_since_epoch().count()) {}
    Stopwatch(const Stopwatch& other) noexcept : start_(other.start_.load()) {}
    Stopwatch& operator=(const Stopwatch& other) noexcept
    {
        if (this != &other) start_.store(other.start_.load());
        return *this;
    }

    /// 重新开始计时；副本拥有独立的起点快照。
    void restart() { start_.store(Clock::now().time_since_epoch().count()); }

    /// @brief 已流逝毫秒数（整数）
    std::int64_t elapsedMs() const
    {
        return std::chrono::duration_cast<std::chrono::milliseconds>(
                   elapsed()).count();
    }

    /// @brief 已流逝微秒数（整数）
    std::int64_t elapsedUs() const
    {
        return std::chrono::duration_cast<std::chrono::microseconds>(
                   elapsed()).count();
    }

    /// @brief 已流逝秒数（浮点）
    double elapsedSeconds() const
    {
        return std::chrono::duration<double>(elapsed()).count();
    }

private:
    Clock::duration elapsed() const
    {
        // 先读取起点快照再取当前时间，避免读数与并发 restart 交错后为负。
        const auto start = Clock::duration(start_.load());
        return Clock::now().time_since_epoch() - start;
    }
    std::atomic<Clock::rep> start_;
};

/**
 * @class Deadline
 * @brief 超时判断工具：以构造时刻为起点，判断是否超时及剩余时间
 */
class Deadline
{
public:
    explicit Deadline(std::int64_t timeout_ms)
        : timeout_ms_(timeout_ms), start_(Clock::now()), immediate_(false) {}

    /// 永不超时的截止时间
    static Deadline infinite() noexcept { return Deadline(-1); }

    /// 立即超时的截止时间
    static Deadline immediate() noexcept
    {
        Deadline d(0);
        d.immediate_ = true;
        return d;
    }

    /// 对应的绝对时间点；infinite() 返回 (TimePoint::max)()
    TimePoint timePoint() const noexcept
    {
        if (immediate_) return start_;
        if (timeout_ms_ <= 0) return (TimePoint::max)();
        const auto dur = std::chrono::milliseconds(timeout_ms_);
        if (dur > (TimePoint::max)() - start_) return (TimePoint::max)();
        return start_ + dur;
    }

    /// 是否已超时（timeout_ms <= 0 表示永不超时；immediate() 立即超时）
    bool expired() const
    {
        if (immediate_) return true;
        if (timeout_ms_ <= 0) return false;
        return elapsedMs() >= timeout_ms_;
    }

    /// 剩余毫秒数；永不超时时返回 -1，immediate() 返回 0
    std::int64_t remainingMs() const
    {
        if (immediate_) return 0;
        if (timeout_ms_ <= 0) return -1;
        std::int64_t left = timeout_ms_ - elapsedMs();
        return left > 0 ? left : 0;
    }

private:
    std::int64_t elapsedMs() const
    {
        return std::chrono::duration_cast<std::chrono::milliseconds>(
                   Clock::now() - start_).count();
    }

    std::int64_t timeout_ms_;
    TimePoint start_;
    bool immediate_ = false;
};

} // namespace Timer
} // namespace LSX_LIB
