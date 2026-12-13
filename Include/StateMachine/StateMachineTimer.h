/**
 * @file StateMachineTimer.h
 * @brief StateMachine 与 TimerWheel 的可选适配层
 * @details 主状态机头零依赖、无内部线程；本头提供把 addTimeout 挂到
 *          LSX_LIB::Timer::TimerWheel 的便捷适配，让状态机在真实工程中
 *          自动按时钟驱动，而无需在主循环里手动 tick()。
 *
 * 依赖：Timer/Timer.h（库内模块）。不引入额外第三方依赖。
 *
 * @author 连思鑫（jinbilianshao）
 * @date 2026-11-11
 * @version 1.0
 *
 * ### 使用示例
 * @code
 * LSX_LIB::Timer::TimerWheel timers;
 * timers.start();
 * LSX_LIB::StateMachine::StateMachine<S, E, Ctx> fsm(S::Idle, ctx);
 * LSX_LIB::StateMachine::TimerDriven<decltype(fsm), S, E> driven(fsm, timers);
 * bool accepted = driven.tryAutoTimeout(S::Idle, 1000, E::Timeout);  // 进入 Idle 1s 后自动派发
 * @endcode
 */
#pragma once

#include <cstdint>
#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#include "StateMachine.h"
#include "Timer/Timer.h"

namespace LSX_LIB {
namespace StateMachine {

/**
 * @class TimerDriven
 * @brief 把状态机的状态进入事件接到 TimerWheel，实现自动超时派发
 * @details 原理：使用内部钩子观察状态提交和恢复，进入新状态时取消旧定时器、
 *          按该状态启动新定时器；用 StateMachine::dispatchIf 核验后派发。
 * @warning 定时器回调运行在 TimerWheel 工作线程，dispatch 是线程安全的，
 *          但业务 Context 若跨线程访问需自行同步。
 */
template <typename SM, typename State, typename Event>
class TimerDriven
{
public:
    using TimerWheelT = LSX_LIB::Timer::TimerWheel;

    // 构造时由调用方暂停状态转换。状态机和 TimerWheel 必须比适配器活得更久。
    TimerDriven(SM& fsm, TimerWheelT& timers)
        : shared_(std::make_shared<Shared>(fsm, timers))
    {
        fsm.attachTimer(this, [weak = std::weak_ptr<Shared>(shared_)](const State& to) {
            if (auto shared = weak.lock())
            {
                std::lock_guard<std::mutex> lock(shared->mutex);
                if (shared->stopped) return;
                shared->current = to;
                arm(shared);
            }
        });
    }

    // 在状态机回调外销毁，避免持有状态机锁等待另一个线程完成派发。
    ~TimerDriven()
    {
        std::unique_lock<std::mutex> lock(shared_->mutex);
        shared_->stopped = true;
        for (auto id : shared_->active) shared_->timers.cancel(id);
        // 先禁止新派发，再解除钩子；获取状态机锁时不能持有适配器锁。
        lock.unlock();
        shared_->fsm.detachTimer(this);
        lock.lock();
        if (shared_->dispatching != std::this_thread::get_id())
            shared_->idle.wait(lock, [this] { return shared_->dispatching == std::thread::id{}; });
    }

    TimerDriven(const TimerDriven&) = delete;
    TimerDriven& operator=(const TimerDriven&) = delete;

    /// 兼容旧调用。需要知道注册结果时用 tryAutoTimeout。
    void autoTimeout(State s, std::int64_t ms, Event e)
    {
        (void)tryAutoTimeout(std::move(s), ms, std::move(e));
    }

    /// 同一状态可注册多条规则。轮未启动、延迟无效或当前状态调度失败时返回 false。
    bool tryAutoTimeout(State s, std::int64_t ms, Event e)
    {
        std::lock_guard<std::mutex> lock(shared_->mutex);
        if (shared_->stopped || !shared_->timers.isRunning() || ms < 0 ||
            ms > std::chrono::duration_cast<std::chrono::milliseconds>(
                (std::chrono::steady_clock::time_point::max)() - std::chrono::steady_clock::now()).count())
            return false;
        shared_->defs.push_back({std::move(s), ms, std::move(e)});
        const auto& def = shared_->defs.back();
        if (!(def.s == shared_->current)) return true;
        try
        {
            if (schedule(shared_, def)) return true;
        }
        catch (...) { shared_->defs.pop_back(); throw; }
        shared_->defs.pop_back();
        return false;
    }

    /// 最近一次状态进入/恢复时，所有匹配规则是否安排成功（不保证后续一定执行）。
    bool schedulingOk() const
    {
        std::lock_guard<std::mutex> lock(shared_->mutex);
        return shared_->scheduled;
    }

private:
    struct Def { State s; std::int64_t ms; Event e; };

    struct Shared
    {
        Shared(SM& machine, TimerWheelT& wheel)
            : fsm(machine), timers(wheel), current(machine.currentState()) {}

        SM& fsm;
        TimerWheelT& timers;
        State current;
        std::mutex mutex;
        std::condition_variable idle;
        std::vector<Def> defs;
        std::vector<LSX_LIB::Timer::TimerId> active;
        bool scheduled = true;
        std::uint64_t generation = 0;
        std::thread::id dispatching;
        bool stopped = false;
    };

    struct DispatchGuard
    {
        Shared& shared;
        ~DispatchGuard()
        {
            {
                std::lock_guard<std::mutex> lock(shared.mutex);
                shared.dispatching = {};
            }
            shared.idle.notify_all();
        }
    };

    // 调用者持有 shared->mutex。
    static void arm(const std::shared_ptr<Shared>& shared)
    {
        ++shared->generation;
        for (auto id : shared->active) shared->timers.cancel(id);
        shared->active.clear();
        shared->scheduled = true;
        for (const auto& def : shared->defs)
            if (def.s == shared->current && !schedule(shared, def)) shared->scheduled = false;
    }

    static bool schedule(const std::shared_ptr<Shared>& shared, const Def& def)
    {
        // 调度后记录 ID 不再分配，避免遗留未登记的任务。
        if (shared->active.size() == shared->active.capacity())
            shared->active.reserve(shared->active.size() * 2 + 1);
        const auto generation = shared->generation;
        const auto id = shared->timers.scheduleOnce(def.ms,
                [weak = std::weak_ptr<Shared>(shared), generation, event = def.e, expected = def.s] {
                    auto state = weak.lock();
                    if (!state) return;
                    {
                        std::lock_guard<std::mutex> lock(state->mutex);
                        if (state->stopped || state->generation != generation) return;
                        state->dispatching = std::this_thread::get_id();
                    }
                    DispatchGuard guard{*state};
                    state->fsm.dispatchIf(event, [&](const State& current) {
                        std::lock_guard<std::mutex> lock(state->mutex);
                        return !state->stopped && state->generation == generation && current == expected;
                    });
                });
        if (!id.isValid()) return false;
        shared->active.push_back(id);
        return true;
    }

    std::shared_ptr<Shared> shared_;
};

} // namespace StateMachine
} // namespace LSX_LIB
