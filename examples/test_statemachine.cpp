/**
 * @file test_statemachine.cpp
 * @brief StateMachine 深度测试：通用性/可扩展/守卫/动作/层次/通配/超时/历史/重入/并发/DOT
 */
#include "../tests/test_framework.h"

#include <atomic>
#include <chrono>
#include <string>
#include <stdexcept>
#include <future>
#include <thread>
#include <vector>

#include "StateMachine/StateMachine.h"
#include "StateMachine/StateMachineTimer.h"
#include "Timer/Timer.h"

using namespace LSX_LIB::StateMachine;

namespace
{
enum class S { Idle, Running, Paused, Stopped, Fault };
enum class E { Start, Pause, Resume, Stop, Reset, Error, Timeout, Tick };
struct Ctx
{
    int entries = 0;
    int exits = 0;
    int transitions = 0;
    int ticks = 0;
    bool allowed = true;
    std::vector<std::string> log;
};
}

LSX_TEST(StateMachine, BasicTransitions) {
    Ctx c;
    StateMachine<S, E, Ctx> fsm(S::Idle, c);
    fsm.addTransition(S::Idle, E::Start, S::Running);
    fsm.addTransition(S::Running, E::Stop, S::Stopped);
    LSX_EXPECT_EQ(fsm.dispatch(E::Start), TransitionResult::Ok);
    LSX_EXPECT_EQ(fsm.currentState(), S::Running);
    LSX_EXPECT_EQ(fsm.dispatch(E::Stop), TransitionResult::Ok);
    LSX_EXPECT_EQ(fsm.currentState(), S::Stopped);
}

LSX_TEST(StateMachine, ConditionalDispatchFiltersStaleEvents) {
    Ctx c;
    StateMachine<S, E, Ctx> fsm(S::Idle, c, true);
    int attempts = 0;
    fsm.onTransition([&](S, E, S, TransitionResult) { ++attempts; });
    fsm.addTransition(S::Idle, E::Start, S::Running);
    fsm.addAnyTransition(E::Reset, S::Idle);
    LSX_EXPECT_EQ(fsm.transitionCount(), 2u);
    const auto still_idle = [](S current) { return current == S::Idle; };
    LSX_EXPECT_EQ(fsm.dispatchIf(E::Start, still_idle), TransitionResult::Ok);
    // 来源已变化，连通配 Reset 也不应进入事件队列。
    LSX_EXPECT_EQ(fsm.dispatchIf(E::Reset, still_idle), TransitionResult::NoTransition);
    LSX_EXPECT_EQ(fsm.currentState(), S::Running);
    LSX_EXPECT_EQ(attempts, 1);
    LSX_EXPECT_EQ(fsm.historySize(), 1u);
}

LSX_TEST(StateMachine, NoTransitionAndStrictMode) {
    Ctx c;
    StateMachine<S, E, Ctx> fsm(S::Idle, c);
    LSX_EXPECT_EQ(fsm.dispatch(E::Stop), TransitionResult::NoTransition);
    LSX_EXPECT_EQ(fsm.currentState(), S::Idle);
    fsm.setStrict(true);
    LSX_EXPECT_EQ(fsm.dispatch(E::Stop), TransitionResult::StrictError);
}

LSX_TEST(StateMachine, EntryAndExitActions) {
    Ctx c;
    StateMachine<S, E, Ctx> fsm(S::Idle, c);
    fsm.onEntry(S::Running, [](Ctx& x) { ++x.entries; x.log.push_back("enter Running"); });
    fsm.onExit(S::Running, [](Ctx& x) { ++x.exits; x.log.push_back("exit Running"); });
    fsm.addTransition(S::Idle, E::Start, S::Running);
    fsm.addTransition(S::Running, E::Stop, S::Stopped);
    fsm.dispatch(E::Start);
    LSX_EXPECT_EQ(c.entries, 1);
    fsm.dispatch(E::Stop);
    LSX_EXPECT_EQ(c.exits, 1);
    LSX_EXPECT_EQ(c.log.size(), 2u);
}

LSX_TEST(StateMachine, TransitionActionAndGuard) {
    Ctx c;
    StateMachine<S, E, Ctx> fsm(S::Idle, c);
    fsm.addTransition(S::Idle, E::Start, S::Running,
        [](Ctx& x) { return x.allowed; },              // guard
        [](Ctx& x) { ++x.transitions; x.log.push_back("go"); });  // action
    c.allowed = false;
    LSX_EXPECT_EQ(fsm.dispatch(E::Start), TransitionResult::GuardRejected);
    LSX_EXPECT_EQ(fsm.currentState(), S::Idle);
    LSX_EXPECT_EQ(c.transitions, 0);
    c.allowed = true;
    LSX_EXPECT_EQ(fsm.dispatch(E::Start), TransitionResult::Ok);
    LSX_EXPECT_EQ(c.transitions, 1);
}

LSX_TEST(StateMachine, GuardRejectedRecordedInHistory) {
    Ctx c;
    StateMachine<S, E, Ctx> fsm(S::Idle, c);
    fsm.addTransition(S::Idle, E::Start, S::Running, [](Ctx&) { return false; });
    fsm.dispatch(E::Start);
    LSX_EXPECT_EQ(fsm.historySize(), 1u);
    LSX_EXPECT_TRUE(fsm.history().back().guard_rejected);
}

LSX_TEST(StateMachine, SelfTransitionTriggersExitEntry) {
    Ctx c;
    StateMachine<S, E, Ctx> fsm(S::Running, c);
    fsm.onExit(S::Running, [](Ctx& x) { ++x.exits; });
    fsm.onEntry(S::Running, [](Ctx& x) { ++x.entries; });
    fsm.addTransition(S::Running, E::Tick, S::Running, {}, [](Ctx& x) { ++x.ticks; });
    fsm.dispatch(E::Tick);
    LSX_EXPECT_EQ(c.exits, 1);
    LSX_EXPECT_EQ(c.entries, 1);
    LSX_EXPECT_EQ(c.ticks, 1);
    LSX_EXPECT_EQ(fsm.currentState(), S::Running);
}

LSX_TEST(StateMachine, AnyTransitionWildcard) {
    Ctx c;
    StateMachine<S, E, Ctx> fsm(S::Running, c);
    fsm.addAnyTransition(E::Error, S::Fault);
    LSX_EXPECT_EQ(fsm.dispatch(E::Error), TransitionResult::Ok);
    LSX_EXPECT_EQ(fsm.currentState(), S::Fault);
    fsm.addTransition(S::Fault, E::Reset, S::Idle);
    fsm.dispatch(E::Reset);
    LSX_EXPECT_EQ(fsm.currentState(), S::Idle);
    LSX_EXPECT_EQ(fsm.dispatch(E::Error), TransitionResult::Ok);  // 任意状态都能 Fault
}

LSX_TEST(StateMachine, ExactBeatsWildcard) {
    Ctx c;
    StateMachine<S, E, Ctx> fsm(S::Idle, c);
    fsm.addAnyTransition(E::Error, S::Fault);
    fsm.addTransition(S::Idle, E::Error, S::Stopped);   // 精确优先
    fsm.dispatch(E::Error);
    LSX_EXPECT_EQ(fsm.currentState(), S::Stopped);
}

LSX_TEST(StateMachine, HierarchicalParentFallback) {
    Ctx c;
    StateMachine<S, E, Ctx> fsm(S::Paused, c);
    fsm.setParent(S::Paused, S::Running);      // Paused 是 Running 的子状态
    fsm.addTransition(S::Running, E::Stop, S::Stopped);  // 父定义，子继承
    LSX_EXPECT_TRUE(fsm.isIn(S::Running));
    LSX_EXPECT_EQ(fsm.dispatch(E::Stop), TransitionResult::Ok);
    LSX_EXPECT_EQ(fsm.currentState(), S::Stopped);
}

LSX_TEST(StateMachine, ChildOverridesParent) {
    Ctx c;
    StateMachine<S, E, Ctx> fsm(S::Paused, c);
    fsm.setParent(S::Paused, S::Running);
    fsm.addTransition(S::Running, E::Reset, S::Idle);
    fsm.addTransition(S::Paused, E::Reset, S::Fault);   // 子覆盖
    fsm.dispatch(E::Reset);
    LSX_EXPECT_EQ(fsm.currentState(), S::Fault);
}

LSX_TEST(StateMachine, TimeoutViaTick) {
    Ctx c;
    StateMachine<S, E, Ctx> fsm(S::Idle, c);
    fsm.addTransition(S::Idle, E::Timeout, S::Fault);
    fsm.addTimeout(S::Idle, 100, E::Timeout);
    LSX_EXPECT_EQ(fsm.tick(50), 0u);
    LSX_EXPECT_EQ(fsm.currentState(), S::Idle);
    LSX_EXPECT_EQ(fsm.tick(150), 1u);
    LSX_EXPECT_EQ(fsm.currentState(), S::Fault);
}

LSX_TEST(StateMachine, SimultaneousTimeoutsUseSnapshot) {
    Ctx c;
    StateMachine<S, E, Ctx> fsm(S::Idle, c);
    fsm.addTransition(S::Idle, E::Start, S::Running);
    fsm.addTransition(S::Running, E::Timeout, S::Fault);
    fsm.addTimeout(S::Idle, 10, E::Start);
    fsm.addTimeout(S::Idle, 10, E::Timeout);
    LSX_EXPECT_EQ(fsm.tick(9), 0u);
    LSX_EXPECT_EQ(fsm.tick(10), 2u);
    LSX_EXPECT_EQ(fsm.currentState(), S::Fault);
    LSX_EXPECT_EQ(fsm.tick(11), 0u);
    const auto snapshot = fsm.history();
    fsm.setHistoryLimit(0);
    LSX_EXPECT_EQ(fsm.historySize(), 0u);
    LSX_EXPECT_EQ(snapshot.size(), 2u);
    LSX_EXPECT_EQ(snapshot[0].event, E::Start);
    LSX_EXPECT_EQ(snapshot[1].from, S::Running);
    LSX_EXPECT_EQ(snapshot[1].time_ms, 10);
}

LSX_TEST(StateMachine, TimeoutRearmedOnReentry) {
    Ctx c;
    StateMachine<S, E, Ctx> fsm(S::Idle, c);
    fsm.addTransition(S::Idle, E::Tick, S::Idle);
    fsm.addTransition(S::Idle, E::Timeout, S::Fault);
    fsm.addTimeout(S::Idle, 100, E::Timeout);
    fsm.tick(80);
    fsm.dispatch(E::Tick);           // 自转换重排超时：从当前时刻重新计时
    LSX_EXPECT_EQ(fsm.tick(170), 0u);
    LSX_EXPECT_EQ(fsm.tick(181), 1u);
    LSX_EXPECT_EQ(fsm.currentState(), S::Fault);
}

LSX_TEST(StateMachine, ReentrantDispatchIsQueued) {
    Ctx c;
    StateMachine<S, E, Ctx> fsm(S::Idle, c);
    std::vector<std::string> order;
    fsm.addTransition(S::Idle, E::Start, S::Running, {}, [&](Ctx&) {
        order.push_back("start-action");
        auto r = fsm.dispatch(E::Stop);           // 动作内重入派发
        LSX_EXPECT_EQ(r, TransitionResult::Busy); // 排队而非递归
        order.push_back("after-dispatch");
    });
    fsm.addTransition(S::Running, E::Stop, S::Stopped, {}, [&](Ctx&) {
        order.push_back("stop-action");
    });
    fsm.dispatch(E::Start);
    LSX_EXPECT_EQ(fsm.currentState(), S::Stopped);
    LSX_EXPECT_EQ(order.size(), 3u);
    LSX_EXPECT_EQ(order[0], std::string("start-action"));
    LSX_EXPECT_EQ(order[2], std::string("stop-action"));
}

LSX_TEST(StateMachine, ObserverSeesAllAttempts) {
    Ctx c;
    StateMachine<S, E, Ctx> fsm(S::Idle, c);
    int ok = 0, rejected = 0, noTrans = 0;
    fsm.onTransition([&](const S&, const E&, const S&, TransitionResult r) {
        if (r == TransitionResult::Ok) ++ok;
        else if (r == TransitionResult::GuardRejected) ++rejected;
        else ++noTrans;
    });
    fsm.addTransition(S::Idle, E::Start, S::Running, [](Ctx&) { return false; });
    fsm.dispatch(E::Start);   // guard 拒绝
    fsm.dispatch(E::Stop);    // 无转换
    fsm.addTransition(S::Idle, E::Reset, S::Idle);
    fsm.dispatch(E::Reset);   // 成功
    LSX_EXPECT_EQ(ok, 1);
    LSX_EXPECT_EQ(rejected, 1);
    LSX_EXPECT_EQ(noTrans, 1);
}

LSX_TEST(StateMachine, HistoryAndLimit) {
    Ctx c;
    StateMachine<S, E, Ctx> fsm(S::Idle, c);
    fsm.setHistoryLimit(3);
    fsm.addTransition(S::Idle, E::Start, S::Running);
    fsm.addTransition(S::Running, E::Pause, S::Paused);
    fsm.addTransition(S::Paused, E::Resume, S::Running);
    fsm.addTransition(S::Running, E::Stop, S::Stopped);
    fsm.dispatch(E::Start); fsm.dispatch(E::Pause);
    fsm.dispatch(E::Resume); fsm.dispatch(E::Stop);
    LSX_EXPECT_EQ(fsm.historySize(), 3u);
    LSX_EXPECT_EQ(fsm.history().front().event, E::Pause);
    fsm.clearHistory();
    LSX_EXPECT_EQ(fsm.historySize(), 0u);
}

LSX_TEST(StateMachine, DotExportContainsStatesAndEdges) {
    Ctx c;
    StateMachine<S, E, Ctx> fsm(S::Idle, c);
    fsm.addTransition(S::Idle, E::Start, S::Running);
    fsm.setParent(S::Paused, S::Running);
    auto dot = fsm.toDot();
    LSX_EXPECT_TRUE(dot.find("digraph fsm") != std::string::npos);
    LSX_EXPECT_TRUE(dot.find("->") != std::string::npos);
    LSX_EXPECT_TRUE(dot.find("doublecircle") != std::string::npos);  // 当前状态标记
    LSX_EXPECT_TRUE(dot.find("dotted") != std::string::npos);        // 层次边
}

LSX_TEST(StateMachine, GenericStringStateAndEvent) {
    struct SCtx { int n = 0; };
    SCtx c;
    StateMachine<std::string, std::string, SCtx> fsm("idle", c);
    fsm.addTransition("idle", "start", "running", {}, [](SCtx& x) { ++x.n; });
    fsm.addAnyTransition("fatal", "fault");
    LSX_EXPECT_EQ(fsm.dispatch("start"), TransitionResult::Ok);
    LSX_EXPECT_EQ(fsm.currentState(), std::string("running"));
    LSX_EXPECT_EQ(c.n, 1);
    fsm.dispatch("fatal");
    LSX_EXPECT_EQ(fsm.currentState(), std::string("fault"));
}

LSX_TEST(StateMachine, GenericIntegerStateAndEvent) {
    struct ICtx { int hits = 0; };
    ICtx c;
    StateMachine<int, int, ICtx> fsm(0, c);
    fsm.addTransition(0, 1, 10);
    fsm.addTransition(10, 2, 20, {}, [](ICtx& x) { ++x.hits; });
    fsm.dispatch(1);
    LSX_EXPECT_EQ(fsm.currentState(), 10);
    fsm.dispatch(2);
    LSX_EXPECT_EQ(fsm.currentState(), 20);
    LSX_EXPECT_EQ(c.hits, 1);
}

LSX_TEST(StateMachine, ForceStateForRecovery) {
    Ctx c;
    StateMachine<S, E, Ctx> fsm(S::Idle, c);
    fsm.onEntry(S::Fault, [](Ctx& x) { ++x.entries; });
    fsm.forceState(S::Fault);
    LSX_EXPECT_EQ(fsm.currentState(), S::Fault);
    LSX_EXPECT_EQ(c.entries, 0);      // forceState 不触发动作
    LSX_EXPECT_EQ(fsm.historySize(), 0u);
}

LSX_TEST(StateMachine, ConcurrentDispatchSerialized) {
    Ctx c;
    StateMachine<S, E, Ctx> fsm(S::Idle, c);
    std::atomic<int> ok{0};
    fsm.addTransition(S::Idle, E::Tick, S::Idle, {}, [&](Ctx& x) { ++x.ticks; ++ok; });
    std::vector<std::thread> ts;
    for (int t = 0; t < 4; ++t)
        ts.emplace_back([&]() { for (int i = 0; i < 100; ++i) fsm.dispatch(E::Tick); });
    for (auto& t : ts) t.join();
    LSX_EXPECT_EQ(ok.load(), 400);
    LSX_EXPECT_EQ(c.ticks, 400);
    LSX_EXPECT_EQ(fsm.currentState(), S::Idle);
}

LSX_TEST(StateMachineTimer, TimerWheelDrivesTimeout) {
    struct C { std::atomic<int> fired{0}; };
    C c;
    std::promise<void> finished;
    auto delivered = finished.get_future();
    LSX_LIB::Timer::TimerWheel timers;
    timers.start();
    StateMachine<S, E, C> fsm(S::Idle, c);
    fsm.addTransition(S::Idle, E::Start, S::Running);
    fsm.addTransition(S::Running, E::Timeout, S::Fault, {}, [&](C& x) {
        ++x.fired;
        finished.set_value();
    });
    {
        TimerDriven<decltype(fsm), S, E> driven(fsm, timers);
        driven.autoTimeout(S::Idle, 10000, E::Timeout);
        driven.autoTimeout(S::Running, 20, E::Timeout);
        LSX_EXPECT_EQ(fsm.dispatch(E::Start), TransitionResult::Ok);
        LSX_EXPECT_EQ(delivered.wait_for(std::chrono::seconds(2)), std::future_status::ready);
    }
    LSX_EXPECT_EQ(timers.size(), 0u); // 离开 Idle 时取消旧定时器。
    timers.shutdown();
    LSX_EXPECT_EQ(fsm.currentState(), S::Fault);
    LSX_EXPECT_EQ(c.fired.load(), 1);
}

LSX_TEST(StateMachine, RegistrationsDuringDispatchApplyToLaterEvents) {
    Ctx ctx;
    StateMachine<S, E, Ctx> fsm(S::Idle, ctx);
    int observed = 0;
    fsm.onExit(S::Idle, [&](Ctx&) { fsm.addTransition(S::Running, E::Tick, S::Fault); });
    fsm.addTransition(S::Idle, E::Start, S::Running, {}, [](Ctx& c) { ++c.ticks; });
    fsm.onTransition([&](S, E event, S, TransitionResult) {
        if (event == E::Start)
            fsm.onTransition([&](S, E, S, TransitionResult) { ++observed; });
    });
    LSX_EXPECT_EQ(fsm.dispatch(E::Start), TransitionResult::Ok);
    LSX_EXPECT_EQ(ctx.ticks, 1);
    LSX_EXPECT_EQ(observed, 0);
    LSX_EXPECT_EQ(fsm.dispatch(E::Tick), TransitionResult::Ok);
    LSX_EXPECT_EQ(fsm.currentState(), S::Fault);
    LSX_EXPECT_EQ(observed, 1);
}

LSX_TEST(StateMachineTimer, DestructionCancelsPendingTimeoutAndDisablesObserver) {
    Ctx ctx;
    LSX_LIB::Timer::TimerWheel timers;
    timers.start();
    StateMachine<S, E, Ctx> fsm(S::Idle, ctx);
    fsm.addTransition(S::Idle, E::Timeout, S::Fault);
    fsm.addTransition(S::Idle, E::Start, S::Running);
    {
        TimerDriven<decltype(fsm), S, E> driven(fsm, timers);
        driven.autoTimeout(S::Idle, 10000, E::Timeout);
        LSX_EXPECT_EQ(timers.size(), 1u);
    }
    LSX_EXPECT_EQ(timers.size(), 0u);
    LSX_EXPECT_EQ(fsm.dispatch(E::Start), TransitionResult::Ok);
    LSX_EXPECT_EQ(fsm.currentState(), S::Running);
}

LSX_TEST(StateMachineTimer, DestructionWaitsForActiveDispatch) {
    using namespace std::chrono_literals;
    Ctx ctx;
    LSX_LIB::Timer::TimerWheel timers;
    StateMachine<S, E, Ctx> fsm(S::Idle, ctx);
    std::promise<void> entered, release;
    auto entered_future = entered.get_future();
    auto gate = release.get_future();
    fsm.addTransition(S::Idle, E::Timeout, S::Fault, {}, [&](Ctx&) {
        entered.set_value();
        gate.wait_for(3s);
    });
    timers.start();

    using Adapter = TimerDriven<decltype(fsm), S, E>;
    auto adapter = std::make_unique<Adapter>(fsm, timers);
    adapter->autoTimeout(S::Idle, 0, E::Timeout);
    const auto started = entered_future.wait_for(2s);
    auto teardown = std::async(std::launch::async, [owned = std::move(adapter)]() mutable {
        owned.reset();
    });
    const auto pending = teardown.wait_for(20ms);
    release.set_value();
    teardown.get();
    LSX_EXPECT_EQ(started, std::future_status::ready);
    LSX_EXPECT_EQ(pending, std::future_status::timeout);
    LSX_EXPECT_EQ(fsm.currentState(), S::Fault);
}

LSX_TEST(StateMachineTimer, ForcedStateIgnoresTimeoutFromPreviousState) {
    using namespace std::chrono_literals;
    Ctx ctx;
    LSX_LIB::Timer::TimerWheel timers;
    StateMachine<S, E, Ctx> fsm(S::Idle, ctx);
    fsm.addTransition(S::Paused, E::Timeout, S::Fault);
    std::promise<void> later;
    auto deadline = later.get_future();
    timers.start();
    TimerDriven<decltype(fsm), S, E> adapter(fsm, timers);
    adapter.autoTimeout(S::Idle, 20, E::Timeout);
    fsm.forceState(S::Paused);
    LSX_EXPECT_TRUE(timers.scheduleOnce(40, [&] { later.set_value(); }).isValid());
    const auto result = deadline.wait_for(2s);
    timers.shutdown();
    LSX_EXPECT_EQ(result, std::future_status::ready);
    LSX_EXPECT_EQ(fsm.currentState(), S::Paused);
}

LSX_TEST(StateMachine, CallbackExceptionsRespectCommitAndDiscardQueuedWork) {
    for (int i = 0; i < 4; ++i) {
        int phase = i;
        Ctx ctx;
        StateMachine<S, E, Ctx> fsm(S::Idle, ctx);
        auto fail = [&] { fsm.dispatch(E::Error); throw 1; };
        fsm.addTimeout(S::Idle, 10, E::Timeout);
        fsm.addTimeout(S::Running, 100, E::Timeout);
        fsm.addAnyTransition(E::Error, S::Fault);
        fsm.addAnyTransition(E::Timeout, S::Stopped);
        fsm.addTransition(S::Idle, E::Start, S::Running, {}, [&](Ctx&) {
            if (phase == 1) fail();
        });
        fsm.onExit(S::Idle, [&](Ctx&) { if (phase == 0) fail(); });
        fsm.onEntry(S::Running, [&](Ctx&) { if (phase == 2) fail(); });
        fsm.onTransition([&](S, E e, S, TransitionResult) { if (phase == 3 && e == E::Start) fail(); });
        bool caught = false;
        try { fsm.dispatch(E::Start); } catch (int) { caught = true; }
        LSX_EXPECT_TRUE(caught);
        const bool committed = phase >= 2;
        LSX_EXPECT_EQ(fsm.currentState(), committed ? S::Running : S::Idle);
        LSX_EXPECT_EQ(fsm.historySize(), committed ? 1u : 0u);
        phase = -1; // let the following ordinary transition complete
        LSX_EXPECT_EQ(fsm.dispatch(E::Tick), TransitionResult::NoTransition);
        LSX_EXPECT_EQ(fsm.currentState(), committed ? S::Running : S::Idle);
        LSX_EXPECT_EQ(fsm.tick(10), committed ? 0u : 1u);
        LSX_EXPECT_EQ(fsm.tick(100), committed ? 1u : 0u);
        LSX_EXPECT_EQ(fsm.currentState(), S::Stopped);
    }
}

LSX_TEST(StateMachine, FirstResultAndConditionalGeneration) {
    Ctx ctx;
    StateMachine<S,E,Ctx> fsm(S::Idle,ctx,true);
    fsm.addTransition(S::Idle, E::Start, S::Running, {}, [&](Ctx&) {
        LSX_EXPECT_EQ(fsm.dispatchIf(E::Stop, [](S s) {return s == S::Idle;}), TransitionResult::Busy);
        LSX_EXPECT_EQ(fsm.dispatch(E::Error), TransitionResult::Busy);
    });
    fsm.addTransition(S::Running, E::Stop, S::Stopped);
    LSX_EXPECT_EQ(fsm.dispatch(E::Start), TransitionResult::Ok);
    LSX_EXPECT_EQ(fsm.currentState(), S::Running);
    LSX_EXPECT_EQ(fsm.historySize(), 1u);
}

LSX_TEST(StateMachine, AddingRulesPreservesActiveDeadline) {
    Ctx ctx;
    StateMachine<S,E,Ctx> fsm(S::Idle,ctx);
    fsm.tick(100000);
    fsm.addTimeout(S::Idle,100,E::Tick);
    fsm.tick(100080);
    fsm.addTimeout(S::Idle,200,E::Pause);
    LSX_EXPECT_EQ(fsm.tick(100100),1u);
    fsm.addTimeout(S::Idle,300,E::Resume);
    LSX_EXPECT_EQ(fsm.tick(100200),0u);
    LSX_EXPECT_EQ(fsm.tick(100280),1u);
    LSX_EXPECT_EQ(fsm.tick(100400),1u);
}

LSX_TEST(StateMachineTimer, RestoreAndEntryExceptionNotifyTimerAdapter) {
    Ctx ctx;
    LSX_LIB::Timer::TimerWheel wheel;
    StateMachine<S,E,Ctx> fsm(S::Idle,ctx);
    TimerDriven<decltype(fsm),S,E> adapter(fsm,wheel);
    LSX_EXPECT_TRUE(!adapter.tryAutoTimeout(S::Idle,30000,E::Timeout));
    wheel.start();
    LSX_EXPECT_TRUE(!adapter.tryAutoTimeout(S::Idle,-1,E::Tick));
    LSX_EXPECT_TRUE(adapter.tryAutoTimeout(S::Running,30000,E::Tick));
    LSX_EXPECT_TRUE(adapter.tryAutoTimeout(S::Running,10000,E::Timeout));
    LSX_EXPECT_EQ(wheel.size(),0u);
    fsm.forceState(S::Running);
    LSX_EXPECT_EQ(wheel.size(),2u);
    fsm.forceState(S::Idle);
    LSX_EXPECT_EQ(wheel.size(),0u);
    fsm.addTransition(S::Idle,E::Start,S::Running);
    fsm.onEntry(S::Running, [](Ctx&) { throw 99; });
    try { fsm.dispatch(E::Start); } catch (int) {}
    LSX_EXPECT_EQ(wheel.size(),2u);
    LSX_EXPECT_TRUE(adapter.schedulingOk());
    wheel.shutdown();
    LSX_EXPECT_TRUE(!adapter.tryAutoTimeout(S::Idle,10000,E::Tick));
    fsm.forceState(S::Running);
    LSX_EXPECT_TRUE(!adapter.schedulingOk());
}

LSX_TEST(StateMachine, DotEscapesAndMatchesNodeIds) {
    Ctx ctx;
    StateMachine<int,int,Ctx> numbers(0,ctx);
    numbers.addTransition(0,1,2);
    LSX_EXPECT_TRUE(numbers.toDot().find("\"S0\" -> \"S2\"") != std::string::npos);
    StateMachine<std::string,std::string,Ctx> named("*",ctx);
    named.addTransition("*","a\"b","C\\D");
    named.addAnyTransition("reset","*");
    const auto dot = named.toDot();
    LSX_EXPECT_TRUE(dot.find("\"S*\" -> \"SC\\\\D\"") != std::string::npos);
    LSX_EXPECT_TRUE(dot.find("a\\\"b") != std::string::npos);
    LSX_EXPECT_TRUE(dot.find("\"ANY\" -> \"S*\"") != std::string::npos);
}

LSX_TEST(StateMachine, StrictnessChangesApplyToNextEvent) {
    for (bool strict : {false, true}) {
        Ctx ctx;
        StateMachine<S,E,Ctx> fsm(S::Idle,ctx,strict);
        std::vector<TransitionResult> seen;
        fsm.onTransition([&](S, E, S, TransitionResult r) {
            seen.push_back(r);
            fsm.setStrict(!strict);
        });
        const auto first = strict ? TransitionResult::StrictError : TransitionResult::NoTransition;
        const auto next = strict ? TransitionResult::NoTransition : TransitionResult::StrictError;
        LSX_EXPECT_EQ(fsm.dispatch(E::Stop), first);
        LSX_EXPECT_EQ(fsm.dispatch(E::Stop), next);
        LSX_EXPECT_EQ(seen.size(), 2u);
        LSX_EXPECT_EQ(seen.at(0), first);
        LSX_EXPECT_EQ(seen.at(1), next);
    }
}

LSX_TEST(StateMachine, DeepParentsBeatWildcard) {
    for (int depth : {1, 31, 32, 33, 40, 256}) {
        Ctx ctx;
        StateMachine<int,E,Ctx> fsm(0,ctx);
        for (int i = 0; i < depth; ++i) fsm.setParent(i,i+1);
        fsm.addTransition(depth,E::Start,-1);
        fsm.addAnyTransition(E::Start,-2);
        LSX_EXPECT_TRUE(fsm.isIn(depth));
        LSX_EXPECT_TRUE(!fsm.isIn(depth+1));
        LSX_EXPECT_EQ(fsm.dispatch(E::Start), TransitionResult::Ok);
        LSX_EXPECT_EQ(fsm.currentState(), -1);
        fsm.forceState(0);
        fsm.addTransition(depth-1,E::Start,-3);
        LSX_EXPECT_EQ(fsm.dispatch(E::Start), TransitionResult::Ok);
        LSX_EXPECT_EQ(fsm.currentState(), -3);
    }
}

LSX_TEST(StateMachine, TickPreservesOnlyUnattemptedTimeoutsBeforeCommit) {
    Ctx ctx;
    StateMachine<S,E,Ctx> fsm(S::Idle,ctx);
    fsm.addTimeout(S::Idle,10,E::Start);
    fsm.addTimeout(S::Idle,10,E::Tick);
    fsm.addTimeout(S::Idle,20,E::Stop);
    fsm.addTransition(S::Idle,E::Start,S::Running,{},[&](Ctx& c) {
        ++c.ticks;
        fsm.addTimeout(S::Idle,5,E::Pause);
        throw 11;
    });
    fsm.addTransition(S::Idle,E::Stop,S::Stopped);
    std::vector<E> seen;
    fsm.onTransition([&](S, E e, S, TransitionResult) { seen.push_back(e); });
    bool caught = false;
    try { fsm.tick(10); } catch (int n) { caught = n == 11; }
    LSX_EXPECT_TRUE(caught);
    LSX_EXPECT_EQ(fsm.currentState(), S::Idle);
    LSX_EXPECT_EQ(fsm.historySize(), 0u);
    LSX_EXPECT_EQ(fsm.tick(11), 1u);
    LSX_EXPECT_EQ(fsm.tick(12), 0u);
    LSX_EXPECT_EQ(fsm.tick(15), 1u);
    LSX_EXPECT_EQ(fsm.tick(20), 1u);
    LSX_EXPECT_EQ(ctx.ticks, 1);
    LSX_EXPECT_EQ(seen.size(), 3u);
    LSX_EXPECT_EQ(seen.at(0), E::Tick);
    LSX_EXPECT_EQ(seen.at(1), E::Pause);
    LSX_EXPECT_EQ(seen.at(2), E::Stop);
    LSX_EXPECT_EQ(fsm.currentState(), S::Stopped);
}

LSX_TEST(StateMachine, TickDoesNotReviveOldGenerationAfterEntryException) {
    Ctx ctx;
    StateMachine<S,E,Ctx> fsm(S::Idle,ctx);
    fsm.addTimeout(S::Idle,10,E::Start);
    fsm.addTimeout(S::Idle,10,E::Stop);
    fsm.addTransition(S::Idle,E::Start,S::Idle);
    fsm.addTransition(S::Idle,E::Stop,S::Stopped);
    fsm.onEntry(S::Idle, [](Ctx& c) { if (++c.entries == 1) throw 12; });
    bool caught = false;
    try { fsm.tick(10); } catch (int n) { caught = n == 12; }
    LSX_EXPECT_TRUE(caught);
    LSX_EXPECT_EQ(fsm.historySize(), 1u);
    LSX_EXPECT_EQ(fsm.tick(11), 0u); // self-transition committed and rearmed a new generation
    LSX_EXPECT_EQ(fsm.tick(20), 2u);
    LSX_EXPECT_EQ(fsm.currentState(), S::Stopped);
}

LSX_TEST(StateMachine, ParentCycleRejectedWithoutChangingLinks) {
    Ctx ctx;
    StateMachine<int,E,Ctx> fsm(0,ctx);
    for (int i = 0; i < 40; ++i) fsm.setParent(i,i+1);
    for (int i : {0,20,40}) {
        bool rejected = false;
        try { fsm.setParent(i,0); } catch (const std::invalid_argument&) { rejected = true; }
        LSX_EXPECT_TRUE(rejected);
        LSX_EXPECT_TRUE(fsm.isIn(40)); // old link is intact after a rejected replacement
    }
}

namespace {
struct Key {
    explicit Key(int value) : id(value) {}
    int id;
    bool operator==(const Key& rhs) const { return id == rhs.id; }
};
struct KeyHash {
    std::size_t operator()(const Key& key) const { return std::hash<int>{}(key.id); }
};
}

LSX_TEST(StateMachine, NonDefaultConstructibleKeysAndCustomDot) {
    Ctx ctx;
    StateMachine<Key,Key,Ctx,KeyHash,KeyHash> fsm(Key(1),ctx);
    fsm.setParent(Key(1),Key(2));
    fsm.onExit(Key(1), [](Ctx& c) { ++c.exits; });
    fsm.onEntry(Key(3), [](Ctx& c) { ++c.entries; });
    fsm.addTransition(Key(2),Key(7),Key(3));
    fsm.addAnyTransition(Key(8),Key(1));
    fsm.addTimeout(Key(1),10,Key(7));
    LSX_EXPECT_TRUE(fsm.isIn(Key(2)));
    LSX_EXPECT_EQ(fsm.tick(9), 0u);
    LSX_EXPECT_EQ(fsm.tick(10), 1u);
    LSX_EXPECT_EQ(fsm.currentState().id, 3);
    LSX_EXPECT_EQ(ctx.exits, 1);
    LSX_EXPECT_EQ(ctx.entries, 1);
    LSX_EXPECT_EQ(fsm.dispatch(Key(8)), TransitionResult::Ok);
    LSX_EXPECT_EQ(fsm.history().at(1).event.id, 8);
    const auto dot = fsm.toDotWith(
        [](const Key& s) { return "node" + std::to_string(s.id); },
        [](const Key& e) { return "e\"" + std::to_string(e.id); });
    LSX_EXPECT_TRUE(dot.find("\"Snode2\" -> \"Snode3\" [label=\"e\\\"7\"]") != std::string::npos);
    LSX_EXPECT_TRUE(dot.find("\"ANY\" -> \"Snode1\"") != std::string::npos);
    LSX_EXPECT_TRUE(dot.find("\"Snode1\" -> \"Snode2\" [style=dotted]") != std::string::npos);
}

LSX_TEST(StateMachine, GuardAwareFallbackAndHierarchy) {
    Ctx ctx;
    StateMachine<S, E, Ctx> fsm(S::Running, ctx);
    fsm.setParent(S::Running, S::Paused);
    fsm.addTransition(S::Paused, E::Tick, S::Stopped, [](Ctx& c) { return c.ticks < 0; });
    fsm.addTransition(S::Running, E::Tick, S::Idle, [](Ctx& c) { return c.ticks >= 10; });
    fsm.addTransition(S::Running, E::Tick, S::Running, [](Ctx& c) { return c.ticks >= 0 && c.ticks < 10; });
    ctx.ticks = 10;
    LSX_EXPECT_EQ(fsm.dispatch(E::Tick), TransitionResult::Ok);
    LSX_EXPECT_EQ(fsm.currentState(), S::Idle);
    fsm.forceState(S::Running);
    ctx.ticks = 3;
    LSX_EXPECT_EQ(fsm.dispatch(E::Tick), TransitionResult::Ok);
    LSX_EXPECT_EQ(fsm.currentState(), S::Running);
    ctx.ticks = -1;
    LSX_EXPECT_EQ(fsm.dispatch(E::Tick), TransitionResult::Ok);
    LSX_EXPECT_EQ(fsm.currentState(), S::Stopped);
}

LSX_TEST(StateMachine, OnExitSelfReplacementAndReentrantForceState) {
    Ctx ctx;
    StateMachine<S, E, Ctx> fsm(S::Idle, ctx);
    auto payload = std::make_shared<int>(77);
    std::weak_ptr<int> weak = payload;
    int seen = 0;
    fsm.onExit(S::Idle, [&, payload](Ctx&) mutable {
        fsm.onExit(S::Idle, [](Ctx&) {});
        seen = *payload;
    });
    payload.reset();
    fsm.addTransition(S::Idle, E::Start, S::Running);
    LSX_EXPECT_EQ(fsm.dispatch(E::Start), TransitionResult::Ok);
    LSX_EXPECT_EQ(seen, 77);
    LSX_EXPECT_TRUE(weak.expired());

    fsm.addTransition(S::Running, E::Error, S::Stopped, {}, [&](Ctx&) {
        fsm.forceState(S::Fault);
    });
    LSX_EXPECT_EQ(fsm.dispatch(E::Error), TransitionResult::NoTransition);
    LSX_EXPECT_EQ(fsm.currentState(), S::Fault);
}

LSX_TEST(StateMachine, GuardReentrantAddTransitionSafe) {
    Ctx ctx;
    StateMachine<S, E, Ctx> fsm(S::Idle, ctx);
    fsm.addTransition(S::Idle, E::Start, S::Running, [&](Ctx&) {
        for (int i = 0; i < 64; ++i)
            fsm.addTransition(S::Paused, E::Tick, S::Stopped);
        return true;
    });
    LSX_EXPECT_EQ(fsm.dispatch(E::Start), TransitionResult::Ok);
    LSX_EXPECT_EQ(fsm.currentState(), S::Running);
}
