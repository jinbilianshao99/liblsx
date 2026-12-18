/**
 * @file test_lock.cpp
 * @brief LockManager 模块深度测试：各锁类型 RAII / MultiLockGuard / Condition
 */
#include "../tests/test_framework.h"
#include <future>
#include <queue>

#include <atomic>
#include <chrono>
#include <shared_mutex>
#include <thread>
#include <vector>

#include "LockGuard.h"
#include "SharedLockGuard.h"
#include "MultiLockGuard.h"
#include "Condition.h"

using namespace LSX_LIB;
using namespace std::chrono_literals;

LSX_TEST(LockGuard, MutexExclusiveAccess) {
    std::mutex m;
    int counter = 0;
    std::vector<std::thread> threads;
    for (int t = 0; t < 8; ++t) {
        threads.emplace_back([&]() {
            for (int i = 0; i < 500; ++i) {
                LockManager::LockGuard<std::mutex> guard(m);
                ++counter;
            }
        });
    }
    for (auto& th : threads) th.join();
    LSX_EXPECT_EQ(counter, 4000);
}

LSX_TEST(LockGuard, RecursiveMutexAllowsReentry) {
    std::recursive_mutex m;
    int depth_ok = 0;
    {
        LockManager::LockGuard<std::recursive_mutex> g1(m);
        {
            LockManager::LockGuard<std::recursive_mutex> g2(m);
            depth_ok = 1;
        }
    }
    LSX_EXPECT_EQ(depth_ok, 1);
}

LSX_TEST(LockGuard, TimedMutexHoldAndRelease) {
    std::timed_mutex m;
    std::atomic<bool> got_first{false}, acquired_after{false};
    std::thread holder([&]() {
        LockManager::LockGuard<std::timed_mutex> g(m);
        got_first = true;
        std::this_thread::sleep_for(100ms);
    });
    holder.join();
    // 持有者退出后应能立即再获取
    {
        LockManager::LockGuard<std::timed_mutex> g(m);
        acquired_after = true;
    }
    LSX_EXPECT_TRUE(got_first.load());
    LSX_EXPECT_TRUE(acquired_after.load());
}

LSX_TEST(LockGuard, DeferredTimedAndFallbackOwnership) {
    std::timed_mutex timed;
    std::unique_lock<std::timed_mutex> exclusive(timed);
    auto conflict = std::async(std::launch::async, [&] {
        LockManager::LockGuard<std::timed_mutex> lock(timed, std::defer_lock);
        return !lock.owns_lock() && !lock.try_lock() && !lock.try_lock_for(10ms) && !lock.owns_lock();
    });
    LSX_EXPECT_TRUE(conflict.get());
    exclusive.unlock();
    LockManager::LockGuard<std::timed_mutex> retry(timed, std::defer_lock);
    LSX_EXPECT_TRUE(retry.try_lock_for(100ms) && retry.owns_lock());

    // 非定时互斥量的 try_lock_for 退化为一次 try_lock。
    std::mutex plain;
    LockManager::LockGuard<std::mutex> fallback(plain, std::defer_lock);
    LSX_EXPECT_TRUE(!fallback.owns_lock() && fallback.try_lock_for(1ms) && fallback.owns_lock());
}

namespace {
struct MillisecondMutex {
    std::timed_mutex mutex;
    int timed = 0, immediate = 0;

    void lock() { mutex.lock(); }
    void unlock() { mutex.unlock(); }
    bool try_lock() { ++immediate; return mutex.try_lock(); }
    bool try_lock_for(std::chrono::milliseconds timeout) {
        ++timed;
        return mutex.try_lock_for(timeout);
    }
};
} // namespace

// 统计实际分派次数，不用线程调度耗时推断走了哪个分支。
LSX_TEST(LockGuard, CustomMutexAcceptsMilliseconds) {
    MillisecondMutex mutex;
    LockManager::LockGuard<MillisecondMutex> lock(mutex, std::defer_lock);
    const bool acquired = lock.try_lock_for(10ms);
    LSX_EXPECT_EQ(lock.owns_lock(), acquired);
    LSX_EXPECT_EQ(mutex.timed, 1);
    LSX_EXPECT_EQ(mutex.immediate, 0);
}

LSX_TEST(LockGuard, CustomMutexFallsBackOnceForMicroseconds) {
    MillisecondMutex mutex;
    LockManager::LockGuard<MillisecondMutex> lock(mutex, std::defer_lock);
    const bool acquired = lock.try_lock_for(100us);
    LSX_EXPECT_EQ(lock.owns_lock(), acquired);
    LSX_EXPECT_EQ(mutex.timed, 0);
    LSX_EXPECT_EQ(mutex.immediate, 1);
}

LSX_TEST(SharedLockGuard, TimedTryLockFailsWhileExclusiveHeld) {
    std::shared_timed_mutex m;
    std::unique_lock<std::shared_timed_mutex> exclusive(m);
    auto try_shared = std::async(std::launch::async, [&] {
        LockManager::SharedLockGuard<std::shared_timed_mutex> lock(m, std::defer_lock);
        return lock.owns_lock() || lock.try_lock_shared() || lock.try_lock_shared_for(50ms) || lock.owns_lock();
    });
    const bool got = try_shared.get();
    exclusive.unlock();
    LSX_EXPECT_TRUE(!got);
    LockManager::SharedLockGuard<std::shared_timed_mutex> lock(m, std::defer_lock);
    LSX_EXPECT_TRUE(lock.try_lock_shared_for(50ms) && lock.owns_lock());
}

LSX_TEST(SharedLockGuard, ReadersParallelWriterExclusive) {
    std::shared_mutex m;
    {
        LockManager::SharedLockGuard<std::shared_mutex> reader(m);
        LSX_EXPECT_TRUE(reader.owns_lock());
        auto second = std::async(std::launch::async, [&] {
            LockManager::SharedLockGuard<std::shared_mutex> shared(m, std::defer_lock);
            return !shared.owns_lock() && shared.try_lock_shared_for(10ms) && shared.owns_lock();
        });
        LSX_EXPECT_TRUE(second.get());
        auto writer = std::async(std::launch::async, [&] {
            LockManager::LockGuard<std::shared_mutex> lock(m, std::defer_lock);
            return lock.try_lock();
        });
        LSX_EXPECT_TRUE(!writer.get());
    }
    LockManager::LockGuard<std::shared_mutex> writer(m, std::defer_lock);
    LSX_EXPECT_TRUE(writer.try_lock() && writer.owns_lock());
}

LSX_TEST(MultiLockGuard, DeadlockAvoidanceDualOrder) {
    // 经典 AB/BA 死锁场景：两个线程以相反顺序拿锁，scoped_lock 语义应保证都不死锁
    std::mutex m1, m2;
    std::atomic<int> done{0};
    std::thread t1([&]() {
        for (int i = 0; i < 100; ++i) {
            LockManager::MultiLockGuard<std::mutex, std::mutex> g(m1, m2);
            ++done;
        }
    });
    std::thread t2([&]() {
        for (int i = 0; i < 100; ++i) {
            LockManager::MultiLockGuard<std::mutex, std::mutex> g(m2, m1);  // 反序
            ++done;
        }
    });
    t1.join();
    t2.join();
    LSX_EXPECT_EQ(done.load(), 200);  // 能数完即未死锁
}

LSX_TEST(MultiLockGuard, TripleLockGuard) {
    std::mutex a, b, c;
    struct EarlyExit {};
    auto available = [](std::mutex& mutex) {
        std::unique_lock<std::mutex> lock(mutex, std::try_to_lock);
        return lock.owns_lock();
    };
    try {
        LockManager::MultiLockGuard<std::mutex, std::mutex, std::mutex> g(a, b, c);
        auto blocked = std::async(std::launch::async, [&] {
            return !available(a) && !available(b) && !available(c);
        });
        LSX_EXPECT_TRUE(blocked.get());
        throw EarlyExit{};
    } catch (const EarlyExit&) {
        LSX_EXPECT_TRUE(available(a) && available(b) && available(c));
    }
}

LSX_TEST(Condition, ManualPredicateLoopReacquiresLock) {
    std::mutex m;
    LockManager::Condition cond;
    bool ready = false;
    // 先持锁再起线程：对端只有在 wait 释放 m 后才能写入和通知。
    std::unique_lock<std::mutex> lock(m);
    std::thread producer([&] {
        {
            std::lock_guard<std::mutex> guard(m);
            ready = true;
        }
        cond.notify_one();
    });
    while (!ready) cond.wait(lock);
    producer.join();
    LSX_EXPECT_TRUE(lock.owns_lock());
}

LSX_TEST(Condition, PredicateWaitAvoidsSpuriousWakeup) {
    // Condition 封装 std::condition_variable_any，要求 BasicLockable —— 用 std::unique_lock
    std::mutex m;
    bool ready = false;
    LockManager::Condition cond;
    std::promise<void> waiting, checked_again;
    auto started = waiting.get_future();
    auto rechecked = checked_again.get_future();
    auto waiter = std::async(std::launch::async, [&]() {
        std::unique_lock<std::mutex> lock(m);
        int checks = 0;
        cond.wait(lock, [&]() {
            if (++checks == 1) waiting.set_value();
            if (checks == 2) checked_again.set_value();
            return ready;
        });
        return lock.owns_lock() && ready;
    });
    started.wait();
    {
        std::lock_guard<std::mutex> lock(m);
        cond.notify_one(); // 唤醒时 ready 仍为 false，等待方须再次检查。
    }
    const auto recheck = rechecked.wait_for(1s);
    const auto before = waiter.wait_for(0ms);
    {
        std::lock_guard<std::mutex> lock(m);
        ready = true;
    }
    cond.notify_one();
    LSX_EXPECT_TRUE(waiter.get());
    LSX_EXPECT_EQ(recheck, std::future_status::ready);
    LSX_EXPECT_EQ(before, std::future_status::timeout);
}

LSX_TEST(Condition, NotifyAllWakesEveryone) {
    std::mutex m;
    bool go = false;
    std::condition_variable registered;
    int count = 0;
    LockManager::Condition cond;
    std::atomic<int> finished{0};
    std::vector<std::thread> waiters;
    for (int i = 0; i < 4; ++i) {
        waiters.emplace_back([&]() {
            std::unique_lock<std::mutex> lock(m);
            ++count;
            registered.notify_one();
            cond.wait(lock, [&]() { return go; });
            ++finished;
        });
    }
    bool ready = false;
    {
        std::unique_lock<std::mutex> lock(m);
        ready = registered.wait_for(lock, 2s, [&] { return count == 4; });
        go = true;
    }
    cond.notify_all();
    for (auto& th : waiters) th.join();
    LSX_EXPECT_TRUE(ready);
    LSX_EXPECT_EQ(finished.load(), 4);
}

LSX_TEST(Condition, WaitAcceptsCopyOnlyAndMoveOnlyPredicates) {
    struct CopyOnly {
        CopyOnly() = default;
        CopyOnly(const CopyOnly&) = default;
        CopyOnly(CopyOnly&&) = delete;
        bool operator()() const { return true; }
    } pred;
    LockManager::Condition cond;
    std::mutex mutex;
    std::unique_lock<std::mutex> lock(mutex);
    cond.wait(lock, pred);
    cond.wait(lock, [p = std::make_unique<bool>(true)] { return *p; });
    LSX_EXPECT_TRUE(lock.owns_lock());
}

LSX_TEST(SharedLockGuard, TimedCustomMutexDispatch) {
    struct Counted {
        int immediate = 0, timed = 0;
        bool try_lock_shared() { ++immediate; return false; }
        bool try_lock_shared_for(std::chrono::milliseconds) { ++timed; return true; }
        void unlock_shared() {}
    } mutex;
    LockManager::SharedLockGuard<Counted> lock(mutex, std::defer_lock);
    LSX_EXPECT_TRUE(lock.try_lock_shared_for(10ms));
    LSX_EXPECT_EQ(mutex.immediate, 0);
    LSX_EXPECT_EQ(mutex.timed, 1);
}

LSX_TEST(Condition, TwoValuesAlreadyPublishedAreConsumedOnceEach) {
    std::mutex mutex;
    std::queue<int> items;
    LockManager::Condition cond;
    std::vector<int> seen;
    items.push(100);
    items.push(200);
    const bool done = true;
    auto consume = [&] {
        std::unique_lock<std::mutex> lock(mutex);
        for (;;) {
            cond.wait(lock, [&] { return done || !items.empty(); });
            if (items.empty()) return;
            seen.push_back(items.front());
            items.pop();
        }
    };
    std::thread a(consume), b(consume);
    a.join();
    b.join();
    LSX_EXPECT_TRUE(seen == std::vector<int>({100, 200}));
}
