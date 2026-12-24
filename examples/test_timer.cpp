/**
 * @file test_timer.cpp
 * @brief Timer 模块深度测试：TimerWheel 一次性/周期/取消/并发、Stopwatch、Deadline
 */
#include "../tests/test_framework.h"
#include <future>

#include <atomic>
#include <chrono>
#include <thread>
#include <unordered_map>
#include <vector>

#include "Timer/Timer.h"

using namespace LSX_LIB;
using namespace std::chrono_literals;

LSX_TEST(TimerWheel, StartStopIdempotent) {
    Timer::TimerWheel timers;
    timers.start();
    timers.start();  // 幂等
    LSX_EXPECT_TRUE(timers.isRunning());
    timers.shutdown();
    timers.shutdown();  // 幂等
    LSX_EXPECT_TRUE(!timers.isRunning());
}

LSX_TEST(TimerWheel, OnceFiresAfterDelay) {
    Timer::TimerWheel timers;
    timers.start();
    std::atomic<bool> fired{false};
    auto id = timers.scheduleOnce(80, [&fired]() { fired = true; });
    LSX_EXPECT_TRUE(id.isValid());
    LSX_EXPECT_TRUE(timers.isActive(id));
    std::this_thread::sleep_for(250ms);
    LSX_EXPECT_TRUE(fired.load());
    LSX_EXPECT_TRUE(!timers.isActive(id));  // 触发后不再活跃
    timers.shutdown();
}

LSX_TEST(TimerWheel, OnceDoesNotFireBeforeDeadline) {
    Timer::TimerWheel timers;
    timers.start();
    std::atomic<bool> fired{false};
    timers.scheduleOnce(400, [&fired]() { fired = true; });
    std::this_thread::sleep_for(150ms);
    LSX_EXPECT_TRUE(!fired.load());  // 未到期不触发
    timers.shutdown();
}

LSX_TEST(TimerWheel, PeriodicFiresRepeatedly) {
    std::promise<void> fifth, release;
    auto done = fifth.get_future();
    auto gate = release.get_future();
    std::atomic<int> ticks{0};
    Timer::TimerWheel timers;
    timers.start();
    auto id = timers.schedulePeriodic(10, [&] {
        if (++ticks == 5) {
            fifth.set_value();
            gate.wait_for(3s);
        }
    });
    const auto reached = done.wait_for(2s);
    const bool cancelled = timers.cancel(id); // 已开始的第 5 次回调还未退出
    const bool active = timers.isActive(id);
    release.set_value();
    timers.shutdown();
    LSX_EXPECT_EQ(reached, std::future_status::ready);
    LSX_EXPECT_TRUE(cancelled && !active);
    LSX_EXPECT_EQ(ticks.load(), 5);
}

LSX_TEST(TimerWheel, CancelBeforeFirePreventsTrigger) {
    Timer::TimerWheel timers;
    timers.start();
    std::atomic<bool> fired{false};
    auto id = timers.scheduleOnce(200, [&fired]() { fired = true; });
    LSX_EXPECT_TRUE(timers.cancel(id));       // 触发前取消成功
    LSX_EXPECT_TRUE(!timers.cancel(id));      // 重复取消失败
    std::this_thread::sleep_for(300ms);
    LSX_EXPECT_TRUE(!fired.load());
    timers.shutdown();
}

LSX_TEST(TimerWheel, CancelFromInsideCallback) {
    std::promise<Timer::TimerId> registered;
    auto id = registered.get_future().share();
    std::promise<bool> result;
    auto done = result.get_future();
    int ticks = 0;
    Timer::TimerWheel timers;
    timers.start();
    registered.set_value(timers.schedulePeriodic(10, [&, id] {
        if (id.wait_for(0ms) != std::future_status::ready) return;
        if (++ticks == 3) result.set_value(timers.cancel(id.get()));
    }));
    const auto status = done.wait_for(2s);
    timers.shutdown();
    LSX_EXPECT_EQ(status, std::future_status::ready);
    LSX_EXPECT_TRUE(done.get());
    LSX_EXPECT_EQ(ticks, 3);
}

LSX_TEST(TimerWheel, EarliestTaskPreemptsDistantDeadline) {
    std::promise<void> fired;
    auto signal = fired.get_future();
    Timer::TimerWheel timers;
    timers.start();
    timers.scheduleOnce(60000, [] {});
    auto late = timers.scheduleOnce(65000, [] {});
    LSX_EXPECT_TRUE(timers.cancel(late));
    timers.scheduleOnce(2, [&] { fired.set_value(); });
    const auto status = signal.wait_for(2s);
    timers.shutdown();
    LSX_EXPECT_EQ(status, std::future_status::ready);
}

LSX_TEST(Stopwatch, ConcurrentRestartAndSnapshot) {
    Timer::Stopwatch sw;
    std::atomic<bool> ready{false};
    std::thread writer([&] {
        while (!ready) std::this_thread::yield();
        for (int i = 0; i < 10000; ++i) sw.restart();
    });
    ready = true;
    bool good = true;
    for (int i = 0; i < 10000; ++i) {
        auto snapshot = sw;
        snapshot = sw;
        if (sw.elapsedMs() < 0 || sw.elapsedUs() < 0 || sw.elapsedSeconds() < 0 ||
            snapshot.elapsedUs() < 0) good = false;
    }
    writer.join();
    LSX_EXPECT_TRUE(good);
}

LSX_TEST(TimerWheel, ScheduleFromInsideCallback) {
    Timer::TimerWheel timers;
    timers.start();
    std::atomic<bool> second_fired{false};
    timers.scheduleOnce(30, [&]() {
        timers.scheduleOnce(30, [&second_fired]() { second_fired = true; });
    });
    std::this_thread::sleep_for(300ms);
    LSX_EXPECT_TRUE(second_fired.load());  // 回调内可再次调度
    timers.shutdown();
}

LSX_TEST(TimerWheel, ManyTimersSingleThread) {
    Timer::TimerWheel timers;
    timers.start();
    std::atomic<int> fired{0};
    std::vector<Timer::TimerId> ids;
    for (int i = 0; i < 200; ++i)
    {
        ids.push_back(timers.scheduleOnce(50 + (i % 100), [&fired]() { ++fired; }));
    }
    LSX_EXPECT_EQ(timers.size(), 200u);  // 200 个定时器
    std::this_thread::sleep_for(400ms);
    LSX_EXPECT_EQ(fired.load(), 200);    // 全部触发
    timers.shutdown();
}

LSX_TEST(TimerWheel, ShutdownCancelsPending) {
    Timer::TimerWheel timers;
    timers.start();
    std::atomic<bool> fired{false};
    timers.scheduleOnce(300, [&fired]() { fired = true; });
    timers.shutdown();  // shutdown 清空未触发定时器
    std::this_thread::sleep_for(400ms);
    LSX_EXPECT_TRUE(!fired.load());
}

LSX_TEST(TimerWheel, ScheduleAfterShutdownReturnsInvalid) {
    Timer::TimerWheel timers;
    timers.start();
    timers.shutdown();
    auto id = timers.scheduleOnce(50, [] {});
    LSX_EXPECT_TRUE(!id.isValid());  // shutdown 后拒绝新定时器
}

LSX_TEST(TimerWheel, DestructorsShutsDownAutomatically) {
    std::atomic<bool> fired{false};
    {
        Timer::TimerWheel timers;
        timers.start();
        timers.schedulePeriodic(20, [&fired]() { fired = true; });
        // 不调用 shutdown，直接析构
    }
    LSX_EXPECT_TRUE(true);  // 析构不挂起即通过
}

LSX_TEST(TimerWheel, MultipleWheelsIndependent) {
    Timer::TimerWheel t1, t2;
    t1.start();
    t2.start();
    std::atomic<int> a{0}, b{0};
    t1.schedulePeriodic(30, [&a]() { ++a; });
    t2.schedulePeriodic(45, [&b]() { ++b; });
    std::this_thread::sleep_for(300ms);
    t1.shutdown();
    t2.shutdown();
    LSX_EXPECT_TRUE(a.load() >= 3 && b.load() >= 2);
}

LSX_TEST(TimerWheel, HandlesAreBoundToTheirWheel) {
    Timer::TimerWheel a, b;
    a.start();
    b.start();
    const auto once = a.scheduleOnce(60000, [] {});
    const auto periodic = b.schedulePeriodic(60000, [] {});
    LSX_EXPECT_TRUE(once.isValid() && periodic.isValid());
    LSX_EXPECT_TRUE(!(once == periodic));

    std::unordered_map<Timer::TimerId, int, Timer::TimerIdHash> tasks;
    tasks.emplace(once, 1);
    tasks.emplace(periodic, 2);
    LSX_EXPECT_EQ(tasks.size(), 2u);
    LSX_EXPECT_TRUE(!a.isActive(periodic) && !b.isActive(once));
    LSX_EXPECT_TRUE(!a.cancel(periodic) && !b.cancel(once));
    LSX_EXPECT_TRUE(a.isActive(once) && b.isActive(periodic));
    LSX_EXPECT_TRUE(a.cancel(once) && b.cancel(periodic));
    LSX_EXPECT_TRUE(!a.isActive(once) && !b.isActive(periodic));
}

LSX_TEST(TimerWheel, HandlesStayUniqueAcrossConcurrentAndRetiredWheels) {
    Timer::TimerId retired;
    {
        Timer::TimerWheel old;
        old.start();
        retired = old.scheduleOnce(60000, [] {});
    }
    LSX_EXPECT_TRUE(retired.isValid());

    Timer::TimerWheel a, b;
    a.start();
    b.start();
    const auto schedule = [](Timer::TimerWheel& wheel) {
        std::vector<Timer::TimerId> ids;
        for (int i = 0; i < 64; ++i)
            ids.push_back(wheel.scheduleOnce(60000, [] {}));
        return ids;
    };
    auto pending = std::async(std::launch::async, schedule, std::ref(a));
    const auto second = schedule(b);
    const auto first = pending.get();
    LSX_EXPECT_TRUE(!a.cancel(retired) && !b.cancel(retired));
    for (const auto id : first) {
        LSX_EXPECT_TRUE(!b.isActive(id) && a.cancel(id));
    }
    for (const auto id : second) {
        LSX_EXPECT_TRUE(b.cancel(id));
    }
}

LSX_TEST(TimerWheel, InvalidParamsRejected) {
    Timer::TimerWheel timers;
    timers.start();
    LSX_EXPECT_TRUE(!timers.scheduleOnce(-1, [] {}).isValid());
    LSX_EXPECT_TRUE(!timers.schedulePeriodic(0, [] {}).isValid());
    LSX_EXPECT_TRUE(!timers.schedulePeriodic(-5, [] {}).isValid());
    LSX_EXPECT_TRUE(!timers.scheduleOnce(50, nullptr).isValid());
    timers.shutdown();
}

// ---------- Stopwatch ----------

LSX_TEST(Stopwatch, MeasuresElapsedMs) {
    using Clock = std::chrono::steady_clock;
    const auto beforeStart = Clock::now();
    Timer::Stopwatch sw;
    const auto afterStart = Clock::now();
    std::this_thread::sleep_for(60ms);
    const auto beforeRead = Clock::now();
    const auto ms = sw.elapsedMs();
    const auto afterRead = Clock::now();
    const auto millis = [](Clock::duration d) {
        return std::chrono::duration_cast<std::chrono::milliseconds>(d).count();
    };
    LSX_EXPECT_TRUE(ms >= millis(beforeRead - afterStart));
    LSX_EXPECT_TRUE(ms <= millis(afterRead - beforeStart));
    const auto beforeRestart = Clock::now();
    sw.restart();
    const auto restarted = sw.elapsedMs();
    LSX_EXPECT_TRUE(restarted >= 0 && restarted <= millis(Clock::now() - beforeRestart));
}

LSX_TEST(Stopwatch, ElapsedSecondsIsConsistent) {
    Timer::Stopwatch sw;
    std::this_thread::sleep_for(50ms);
    // 两次读取之间可能被抢占；用夹在前后的单调时钟读数核对单位，
    // 不让调度延迟成为计时器自身的误差。整数结果会向下截断。
    const auto beforeMs = sw.elapsedMs();
    const auto beforeUs = sw.elapsedUs();
    const double seconds = sw.elapsedSeconds();
    const auto afterUs = sw.elapsedUs();
    const auto afterMs = sw.elapsedMs();
    LSX_EXPECT_TRUE(seconds >= 0.049);
    LSX_EXPECT_TRUE(seconds * 1000.0 >= beforeMs && seconds * 1000.0 < afterMs + 1.0);
    LSX_EXPECT_TRUE(seconds * 1e6 + 1e-6 >= beforeUs && seconds * 1e6 < afterUs + 1.000001);
}

// ---------- Deadline ----------

LSX_TEST(Deadline, ExpiredAfterTimeout) {
    Timer::Deadline d(80);
    LSX_EXPECT_TRUE(!d.expired());
    std::this_thread::sleep_for(120ms);
    LSX_EXPECT_TRUE(d.expired());
    LSX_EXPECT_EQ(d.remainingMs(), 0);
}

LSX_TEST(Deadline, NeverExpiresWithZero) {
    Timer::Deadline d(0);  // <=0 表示永不超时
    LSX_EXPECT_TRUE(!d.expired());
    LSX_EXPECT_EQ(d.remainingMs(), -1);
    std::this_thread::sleep_for(30ms);
    LSX_EXPECT_TRUE(!d.expired());  // 仍然不超时
}

LSX_TEST(Deadline, RemainingCountsDown) {
    Timer::Deadline d(500);
    std::int64_t r1 = d.remainingMs();
    std::this_thread::sleep_for(60ms);
    std::int64_t r2 = d.remainingMs();
    LSX_EXPECT_TRUE(r1 > r2);
    LSX_EXPECT_TRUE(r1 <= 500 && r2 >= 0);
}

LSX_TEST(TimerWheel, CallbackShutdownAndExternalJoin) {
    Timer::TimerWheel timers;
    std::promise<void> done;
    auto completion = done.get_future();
    timers.start();
    LSX_EXPECT_TRUE(timers.scheduleOnce(0, [&] {
        timers.shutdown();
        done.set_value();
    }).isValid());
    const auto result = completion.wait_for(2s);
    timers.shutdown();
    timers.start(); // 关闭后不能重新启动
    LSX_EXPECT_EQ(result, std::future_status::ready);
    LSX_EXPECT_TRUE(!timers.scheduleOnce(0, [] {}).isValid());
}

LSX_TEST(TimerWheel, CancelReleasesCaptureOutsideLock) {
    std::atomic<bool> released{false};
    Timer::TimerWheel wheel;
    wheel.start();
    auto owner = std::shared_ptr<int>(new int(1), [&](int* p) {
        delete p;
        released = wheel.size() == 0; // 析构时允许再次查询同一定时器
    });
    const auto id = wheel.scheduleOnce(60000, [owner] {});
    owner.reset();
    LSX_EXPECT_TRUE(wheel.cancel(id));
    LSX_EXPECT_TRUE(released.load());
    LSX_EXPECT_TRUE(!wheel.cancel(id));
    wheel.shutdown();
}

LSX_TEST(TimerWheel, PeriodicMutableStateSurvivesRequeue) {
    std::promise<void> reached;
    auto done = reached.get_future();
    std::promise<Timer::TimerId> registered;
    auto id = registered.get_future().share();
    int calls = 0;
    Timer::TimerWheel wheel;
    wheel.start();
    registered.set_value(wheel.schedulePeriodic(10, [&, index = 0]() mutable {
        ++calls;
        if (++index == 3 && wheel.cancel(id.get())) reached.set_value();
    }));
    const auto result = done.wait_for(2s);
    wheel.shutdown();
    LSX_EXPECT_EQ(result, std::future_status::ready);
    LSX_EXPECT_EQ(calls, 3);
}

LSX_TEST(TimerWheel, FixedRateAndCancelAll) {
    Timer::TimerWheel wheel;
    wheel.start();
    std::atomic<int> ticks{0};
    auto id = wheel.scheduleFixedRate(20, [&] { ++ticks; });
    LSX_EXPECT_TRUE(id.isValid());
    std::this_thread::sleep_for(130ms);
    wheel.cancelAll();
    const int snapshot = ticks.load();
    LSX_EXPECT_EQ(wheel.size(), 0u);
    LSX_EXPECT_TRUE(snapshot >= 3);
    std::this_thread::sleep_for(80ms);
    LSX_EXPECT_EQ(ticks.load(), snapshot);
    wheel.shutdown();
}

LSX_TEST(Deadline, InfiniteImmediateAndTimePoint) {
    const auto inf = Timer::Deadline::infinite();
    LSX_EXPECT_TRUE(!inf.expired());
    LSX_EXPECT_EQ(inf.remainingMs(), -1);
    LSX_EXPECT_TRUE(inf.timePoint() == Timer::TimePoint::max());

    const auto imm = Timer::Deadline::immediate();
    LSX_EXPECT_TRUE(imm.expired());
    LSX_EXPECT_EQ(imm.remainingMs(), 0);
}
