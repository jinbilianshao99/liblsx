/**
 * @file test_thread.cpp
 * @brief Thread 模块深度测试：ThreadWrapper 生命周期 / Scheduler 调度 / ThreadPool 并发
 */
#include "../tests/test_framework.h"

#include <atomic>
#include <chrono>
#include <future>
#include <thread>
#include <vector>

#include "ThreadWrapper.h"
#include "Scheduler.h"
#include "ThreadPool.h"

using namespace LSX_LIB;
using namespace std::chrono_literals;

// ---------- ThreadWrapper ----------

LSX_TEST(ThreadWrapper, StartStopRunsTask) {
    Thread::ThreadWrapper tw;
    std::atomic<int> ran{0};
    tw.setTask([&ran]() {
        for (int i = 0; i < 8; ++i) { ++ran; std::this_thread::sleep_for(10ms); }
    });
    tw.start();
    std::this_thread::sleep_for(250ms);
    LSX_EXPECT_TRUE(ran.load() >= 1);
    tw.stop();
    int after_stop = ran.load();
    std::this_thread::sleep_for(100ms);
    LSX_EXPECT_EQ(after_stop, ran.load());  // stop 后不再增长
}

LSX_TEST(ThreadWrapper, StopWithoutStartIsSafe) {
    Thread::ThreadWrapper tw;
    tw.stop();  // 未 start 就 stop，不应崩溃或挂起
    LSX_EXPECT_TRUE(tw.getState() == Thread::ThreadState::STOPPED ||
                    tw.getState() == Thread::ThreadState::INIT);
}

LSX_TEST(ThreadWrapper, StartWithoutTaskIsRejected) {
    Thread::ThreadWrapper tw;
    tw.start();  // 无任务启动
    std::this_thread::sleep_for(50ms);
    // 库的行为：无任务线程应立即进入 STOPPED 而非挂起
    LSX_EXPECT_TRUE(tw.getState() != Thread::ThreadState::RUNNING);
    tw.stop();
}

LSX_TEST(ThreadWrapper, PauseResumeStateTransitions) {
    // 库语义：暂停检查发生在每次任务调用之前，任务单次执行后线程退出。
    // 因此本测试验证 pause/resume 状态转换安全、不挂起、最终可停止。
    Thread::ThreadWrapper tw;
    std::atomic<int> counter{0};
    tw.setTask([&tw, &counter]() {
        while (!tw.isStopRequested()) {
            ++counter;
            std::this_thread::sleep_for(5ms);
        }
    });
    tw.start();
    std::this_thread::sleep_for(80ms);
    tw.pause();
    LSX_EXPECT_TRUE(tw.getState() == Thread::ThreadState::PAUSED);
    tw.resume();
    LSX_EXPECT_TRUE(tw.getState() == Thread::ThreadState::RUNNING);
    tw.stop();
    LSX_EXPECT_TRUE(counter.load() >= 1);
    LSX_EXPECT_TRUE(tw.getState() == Thread::ThreadState::STOPPED);
}

LSX_TEST(ThreadWrapper, RestartWorks) {
    Thread::ThreadWrapper tw;
    std::atomic<int> runs{0};
    tw.setTask([&runs]() { ++runs; });
    tw.start();
    std::this_thread::sleep_for(100ms);
    tw.stop();
    int first = runs.load();
    LSX_EXPECT_TRUE(first >= 1);
    // 显式 stop 清除了旧绑定，先为 restart 绑定新任务。
    tw.setTask([&runs]() {
        ++runs;
        std::this_thread::sleep_for(20ms);
    });
    tw.restart();
    std::this_thread::sleep_for(200ms);
    tw.stop();
    LSX_EXPECT_TRUE(runs.load() > first);
}

namespace {
// 让旧线程在已发布 STOPPED 但尚未 join 完成的窗口内等待，不靠固定休眠猜测时序。
void checkRebindWhileJoining(bool restart) {
    struct ExitGate {
        std::promise<void>& entered;
        std::future<void>& release;
        ~ExitGate() {
            entered.set_value();
            release.wait_for(5s);
        }
    };

    std::promise<void> entered, release;
    auto exiting = entered.get_future();
    auto gate = release.get_future();
    std::atomic<int> oldRuns{0}, newRuns{0};
    Thread::ThreadWrapper worker;
    worker.setTask([&] {
        if (++oldRuns == 1) {
            thread_local ExitGate onExit{entered, gate};
            (void)onExit;
        }
    });
    worker.start();
    LSX_EXPECT_EQ(exiting.wait_for(2s), std::future_status::ready);
    LSX_EXPECT_EQ(worker.getState(), Thread::ThreadState::STOPPED);

    auto joining = std::async(std::launch::async, [&] {
        if (restart) worker.restart();
        else worker.stop();
    });
    const auto deadline = std::chrono::steady_clock::now() + 2s;
    while (!worker.isStopRequested() && std::chrono::steady_clock::now() < deadline)
        std::this_thread::sleep_for(1ms);
    const bool waiting = worker.isStopRequested() &&
                         joining.wait_for(0ms) == std::future_status::timeout;
    worker.setTask([&] { ++newRuns; });
    const auto rebound = worker.getState();
    release.set_value();
    joining.get();
    LSX_EXPECT_TRUE(waiting);
    LSX_EXPECT_EQ(rebound, Thread::ThreadState::INIT);
    if (!restart) LSX_EXPECT_EQ(worker.getState(), Thread::ThreadState::INIT);

    const auto waitForCompletion = [&] {
        const auto end = std::chrono::steady_clock::now() + 2s;
        while (worker.getState() != Thread::ThreadState::STOPPED &&
               std::chrono::steady_clock::now() < end)
            std::this_thread::sleep_for(1ms);
        LSX_EXPECT_EQ(worker.getState(), Thread::ThreadState::STOPPED);
    };
    if (restart) waitForCompletion();
    worker.start();
    waitForCompletion();
    worker.stop();
    LSX_EXPECT_EQ(oldRuns.load(), 1);
    LSX_EXPECT_EQ(newRuns.load(), restart ? 2 : 1);
}
} // namespace

LSX_TEST(ThreadWrapper, RestartKeepsRebindWhileJoining) {
    checkRebindWhileJoining(true);
}

LSX_TEST(ThreadWrapper, StopKeepsRebindWhileJoining) {
    checkRebindWhileJoining(false);
}

LSX_TEST(ThreadWrapper, TaskExceptionDoesNotCrash) {
    Thread::ThreadWrapper tw;
    tw.setTask([]() { throw std::runtime_error("task exception"); });
    tw.start();
    std::this_thread::sleep_for(100ms);
    tw.stop();  // 任务抛异常后线程应自行退出，stop 不挂起
    LSX_EXPECT_TRUE(true);
}

LSX_TEST(ThreadWrapper, StopRequestedVisibleImmediately) {
    std::promise<void> entered, observed, release;
    auto ready = entered.get_future();
    auto seen = observed.get_future();
    auto gate = release.get_future();
    Thread::ThreadWrapper tw;
    tw.setTask([&] {
        entered.set_value();
        const auto until = std::chrono::steady_clock::now() + 3s;
        while (!tw.isStopRequested() && std::chrono::steady_clock::now() < until)
            std::this_thread::yield();
        if (tw.isStopRequested()) observed.set_value();
        gate.wait_for(3s);
    });
    tw.start();
    const auto started = ready.wait_for(2s);
    auto stopping = std::async(std::launch::async, [&] { tw.stop(); });
    const auto notified = seen.wait_for(2s);
    const auto pending = stopping.wait_for(0ms);
    release.set_value();
    stopping.get();
    LSX_EXPECT_EQ(started, std::future_status::ready);
    LSX_EXPECT_EQ(notified, std::future_status::ready);
    LSX_EXPECT_EQ(pending, std::future_status::timeout);
}

LSX_TEST(ThreadWrapper, ReleaseRetiredTasksOutsideLocks) {
    int retired = 0;
    Thread::ThreadWrapper tw;
    auto first = std::shared_ptr<int>(new int, [&](int* p) { delete p; tw.pause(); ++retired; });
    auto second = std::shared_ptr<int>(new int, [&](int* p) { delete p; tw.stop(); ++retired; });
    tw.setTask([first]{});
    first.reset();
    tw.setTask([second]{});
    second.reset();
    LSX_EXPECT_EQ(retired, 1);
    tw.stop();
    LSX_EXPECT_EQ(retired, 2);
}

LSX_TEST(ThreadWrapper, ConcurrentExtensionReplacement) {
    struct Extensions final : Thread::IThreadPool, Thread::ICommunicator {
        std::atomic<int>& count;
        explicit Extensions(std::atomic<int>& value) : count(value) {}
        ~Extensions() override { ++count; }
        void enqueue(std::function<void()>) override {}
        void shutdown() override {}
        void postMessage(const std::string&) override {}
        void registerHandler(std::function<void(const std::string&)>) override {}
    };
    std::atomic<int> destroyed{0};
    Thread::ThreadWrapper tw;
    auto replace = [&] {
        for (int i = 0; i < 100; ++i) {
            auto next = std::make_shared<Extensions>(destroyed);
            tw.setThreadPool(next);
            tw.setCommunicator(next);
        }
    };
    std::thread a(replace), b(replace);
    a.join();
    b.join();
    tw.setThreadPool(nullptr);
    tw.setCommunicator(nullptr);
    LSX_EXPECT_EQ(destroyed.load(), 200);
}

LSX_TEST(Scheduler, PendingCaptureCanReenterShutdown) {
    std::atomic<int> releases{0};
    Thread::Scheduler scheduler;
    auto state = std::shared_ptr<int>(new int, [&](int* p) {
        delete p;
        scheduler.shutdown();
        ++releases;
    });
    scheduler.scheduleOnce(60000, [state] {});
    state.reset();
    scheduler.shutdown();
    LSX_EXPECT_EQ(releases.load(), 1);
}

LSX_TEST(ThreadPool, MovesOwnedArgumentsAndPreservesExplicitReferences) {
    Thread::ThreadPool pool(1);
    auto answer = pool.enqueue([](std::unique_ptr<int> p) { return *p; }, std::make_unique<int>(42));
    LSX_EXPECT_EQ(answer.get(), 42);
    auto owned = pool.submit([p = std::make_unique<int>(17)] { return *p; });
    LSX_EXPECT_EQ(owned.get(), 17);
    struct Counter { int value = 0; void add(int n) { value += n; } } counter;
    pool.enqueue(&Counter::add, std::ref(counter), 3).get();
    LSX_EXPECT_EQ(counter.value, 3);
    int copied = 1;
    LSX_EXPECT_EQ(pool.enqueue([](int& n) { return ++n; }, copied).get(), 2);
    LSX_EXPECT_EQ(copied, 1);
}

LSX_TEST(ThreadPool, ExternalWaitIdleAfterWorkerExit) {
    Thread::ThreadPool pool(1);
    pool.submit([] {}).get();
    pool.shutdown();
    // A new thread may immediately reuse the joined worker's ID.
    std::async(std::launch::async, [&] { pool.waitIdle(); }).get();
}

// ---------- Scheduler ----------

LSX_TEST(Scheduler, PeriodicTaskExecutesRepeatedly) {
    Thread::Scheduler sched;
    std::atomic<int> ticks{0};
    sched.schedulePeriodic(30, [&ticks]() { ++ticks; });
    std::this_thread::sleep_for(350ms);
    sched.shutdown();  // 关键回归点：v0.1.1 修复的死锁
    LSX_EXPECT_TRUE(ticks.load() >= 5);
    LSX_EXPECT_TRUE(ticks.load() <= 20);  // 不应失控狂跑
}

LSX_TEST(Scheduler, ShutdownWithoutTasksIsSafe) {
    Thread::Scheduler sched;
    sched.shutdown();  // 空调度器直接关闭
    LSX_EXPECT_TRUE(true);
}

LSX_TEST(Scheduler, OnceTaskRunsAfterDelay) {
    Thread::Scheduler sched;
    std::atomic<bool> fired{false};
    sched.scheduleOnce(60, [&fired]() { fired = true; });
    LSX_EXPECT_TRUE(!fired.load());
    std::this_thread::sleep_for(250ms);
    LSX_EXPECT_TRUE(fired.load());
    sched.shutdown();
}

LSX_TEST(Scheduler, PeriodicTaskExceptionDoesNotKillLoop) {
    Thread::Scheduler sched;
    std::atomic<int> ticks{0};
    sched.schedulePeriodic(30, [&ticks]() {
        ++ticks;
        if (ticks.load() % 2 == 0) throw std::runtime_error("periodic boom");
    });
    std::this_thread::sleep_for(300ms);
    sched.shutdown();
    LSX_EXPECT_TRUE(ticks.load() >= 3);  // 异常后循环继续
}

LSX_TEST(Scheduler, MultiplePeriodicTasksIndependent) {
    Thread::Scheduler sched;
    std::atomic<int> a{0}, b{0};
    sched.schedulePeriodic(25, [&a]() { ++a; });
    sched.schedulePeriodic(40, [&b]() { ++b; });
    std::this_thread::sleep_for(300ms);
    sched.shutdown();
    LSX_EXPECT_TRUE(a.load() >= 3 && b.load() >= 2);
}

// ---------- ThreadPool ----------

LSX_TEST(ThreadPool, FutureReturnsComputedValue) {
    Thread::ThreadPool pool(4);
    auto fut = pool.enqueue([](int a, int b) { return a * b; }, 6, 7);
    LSX_EXPECT_EQ(fut.get(), 42);
}

LSX_TEST(ThreadPool, ConcurrentTasksAllComplete) {
    Thread::ThreadPool pool(4);
    std::vector<std::future<int>> futs;
    for (int i = 0; i < 32; ++i) {
        futs.push_back(pool.enqueue([i]() { return i * i; }));
    }
    for (int i = 0; i < 32; ++i) {
        LSX_EXPECT_EQ(futs[i].get(), i * i);
    }
}

LSX_TEST(ThreadPool, TasksRunOnMultipleWorkerThreads) {
    Thread::ThreadPool pool(2);
    std::promise<void> release;
    auto gate = release.get_future().share();
    std::promise<std::thread::id> first, second;
    auto first_id = first.get_future();
    auto second_id = second.get_future();
    auto occupy_worker = [gate](std::promise<std::thread::id>& started) {
        started.set_value(std::this_thread::get_id());
        gate.wait();
    };
    auto task1 = pool.enqueue(occupy_worker, std::ref(first));
    auto task2 = pool.enqueue(occupy_worker, std::ref(second));
    const auto first_state = first_id.wait_for(2s);
    const auto second_state = second_id.wait_for(2s);
    release.set_value();
    task1.get();
    task2.get();

    LSX_EXPECT_EQ(first_state, std::future_status::ready);
    LSX_EXPECT_EQ(second_state, std::future_status::ready);
    LSX_EXPECT_TRUE(first_id.get() != second_id.get());
}

LSX_TEST(ThreadPool, VoidTasksAndExceptions) {
    Thread::ThreadPool pool(2);
    std::atomic<int> done{0};
    auto ok = pool.enqueue([&done]() { ++done; });
    ok.get();
    LSX_EXPECT_EQ(done.load(), 1);
    auto boom = pool.enqueue([]() { throw std::logic_error("expected"); });
    bool caught = false;
    try { boom.get(); } catch (const std::exception&) { caught = true; }
    LSX_EXPECT_TRUE(caught);  // 异常应通过 future 传播
}

LSX_TEST(ThreadPool, RequestStopRejectsNewWorkAndDrainsQueue) {
    Thread::ThreadPool pool(1);
    std::promise<void> release;
    auto running = pool.enqueue([gate = release.get_future()]() {
        return gate.wait_for(3s);
    });
    auto queued = pool.enqueue([] { return 42; });

    pool.requestStop();
    pool.requestStop();
    auto rejected = pool.enqueue([] { return 0; });
    const auto queued_state = queued.wait_for(0ms);
    release.set_value();
    pool.shutdown();

    LSX_EXPECT_TRUE(!rejected.valid());
    LSX_EXPECT_EQ(queued_state, std::future_status::timeout);
    LSX_EXPECT_EQ(running.get(), std::future_status::ready);
    LSX_EXPECT_EQ(queued.get(), 42);
}

LSX_TEST(ThreadPool, ConcurrentShutdownWaitsForQueuedWork) {
    Thread::ThreadPool pool(1);
    std::promise<void> release;
    auto running = pool.enqueue([gate = release.get_future()]() {
        return gate.wait_for(3s);
    });
    auto queued = pool.enqueue([] { return 42; }).share();

    auto stop_and_check = [&pool, queued] {
        pool.shutdown();
        return queued.wait_for(0ms);
    };
    auto first = std::async(std::launch::async, stop_and_check);
    auto second = std::async(std::launch::async, stop_and_check);
    const auto first_state = first.wait_for(20ms);
    const auto second_state = second.wait_for(20ms);
    release.set_value();

    LSX_EXPECT_EQ(first_state, std::future_status::timeout);
    LSX_EXPECT_EQ(second_state, std::future_status::timeout);
    LSX_EXPECT_EQ(first.get(), std::future_status::ready);
    LSX_EXPECT_EQ(second.get(), std::future_status::ready);
    LSX_EXPECT_EQ(running.get(), std::future_status::ready);
    LSX_EXPECT_EQ(queued.get(), 42);
}

LSX_TEST(ThreadPool, WorkerShutdownCanCoincideWithExternalShutdown) {
    Thread::ThreadPool pool(1);
    std::promise<void> release;
    auto worker = pool.enqueue([&pool, gate = release.get_future()]() {
        const auto state = gate.wait_for(3s);
        if (state == std::future_status::ready)
            pool.shutdown();
        return state;
    });
    auto queued = pool.enqueue([] { return 42; });
    auto external = std::async(std::launch::async, [&] { pool.shutdown(); });
    const auto external_state = external.wait_for(20ms);
    release.set_value();

    external.get();
    LSX_EXPECT_EQ(worker.get(), std::future_status::ready);
    LSX_EXPECT_EQ(external_state, std::future_status::timeout);
    LSX_EXPECT_EQ(queued.get(), 42);
}

LSX_TEST(ThreadWrapper, CanStartAgainAfterTaskReturns) {
    Thread::ThreadWrapper worker;
    std::promise<void> second;
    auto completed = second.get_future();
    int calls = 0;
    worker.setTask([&] {
        if (++calls == 2) second.set_value();
    });
    worker.start();
    const auto deadline = std::chrono::steady_clock::now() + 2s;
    while (worker.getState() != Thread::ThreadState::STOPPED &&
           std::chrono::steady_clock::now() < deadline)
        std::this_thread::sleep_for(1ms);
    LSX_EXPECT_EQ(worker.getState(), Thread::ThreadState::STOPPED);
    worker.start();
    const auto result = completed.wait_for(2s);
    worker.stop();
    LSX_EXPECT_EQ(result, std::future_status::ready);
}

LSX_TEST(ThreadWrapper, LegacyDetachedFlagStillWaitsForTaskOnStop) {
    Thread::ThreadWrapper worker;
    std::promise<void> entered, release;
    auto entered_future = entered.get_future();
    auto gate = release.get_future();
    worker.setTask([&] {
        entered.set_value();
        gate.wait_for(3s);
    });
    worker.start(true);
    const auto began = entered_future.wait_for(2s);
    auto stopped = std::async(std::launch::async, [&] { worker.stop(); });
    const auto pending = stopped.wait_for(20ms);
    release.set_value();
    stopped.get();
    LSX_EXPECT_EQ(began, std::future_status::ready);
    LSX_EXPECT_EQ(pending, std::future_status::timeout);
}

LSX_TEST(Scheduler, FinishedOnceTaskReleasesCaptureWhileIdle) {
    Thread::Scheduler scheduler;
    auto resource = std::make_shared<int>(42);
    std::weak_ptr<int> lifetime = resource;
    auto done = std::make_shared<std::promise<int>>();
    auto value = done->get_future();
    scheduler.scheduleOnce(1, [resource, done] { done->set_value(*resource); });
    resource.reset();

    LSX_EXPECT_TRUE(value.wait_for(2s) == std::future_status::ready);
    LSX_EXPECT_EQ(value.get(), 42);
    const auto deadline = std::chrono::steady_clock::now() + 2s;
    while (!lifetime.expired() && std::chrono::steady_clock::now() < deadline)
        std::this_thread::sleep_for(1ms);
    LSX_EXPECT_TRUE(lifetime.expired());
}

LSX_TEST(Scheduler, SelfStopReclaimsPendingTasksAcrossReuse) {
    std::atomic<int> runs{0};
    Thread::Scheduler scheduler;
    std::vector<std::weak_ptr<int>> pending;
    for (int i = 0; i < 16; ++i) {
        auto resource = std::make_shared<int>(i);
        pending.emplace_back(resource);
        auto stopped = std::make_shared<std::promise<void>>();
        auto requested = stopped->get_future();
        scheduler.scheduleOnce(0, [&, stopped, resource] {
            scheduler.scheduleOnce(60000, [resource, &runs] { ++runs; });
            scheduler.shutdown(); // 子任务可能尚未进入调度包装函数。
            stopped->set_value();
        });
        resource.reset();
        LSX_EXPECT_EQ(requested.wait_for(2s), std::future_status::ready);
    }

    // 不能依赖外部 shutdown 帮忙回收：检查完再由析构函数汇合。
    const auto deadline = std::chrono::steady_clock::now() + 2s;
    for (const auto& lifetime : pending) {
        while (!lifetime.expired() && std::chrono::steady_clock::now() < deadline)
            std::this_thread::sleep_for(1ms);
        LSX_EXPECT_TRUE(lifetime.expired());
    }
    LSX_EXPECT_EQ(runs.load(), 0);
}

LSX_TEST(Scheduler, NonpositivePeriodicIntervalDoesNotRun) {
    std::atomic<int> runs{0};
    Thread::Scheduler scheduler;
    scheduler.schedulePeriodic(0, [&] { ++runs; });
    scheduler.schedulePeriodic(-10, [&] { ++runs; });
    auto done = std::make_shared<std::promise<void>>();
    auto finished = done->get_future();
    scheduler.scheduleOnce(10, [done] { done->set_value(); });
    LSX_EXPECT_TRUE(finished.wait_for(2s) == std::future_status::ready);
    scheduler.shutdown();
    LSX_EXPECT_EQ(runs.load(), 0);
}

LSX_TEST(ThreadPool, DirectTasksIsolateExceptionsAndKeepWorkerAlive) {
    Thread::ThreadPool pool(1);
    Thread::IThreadPool& direct = pool;
    std::atomic<int> ran{0};
    direct.enqueue({});
    direct.enqueue([&] { ++ran; throw std::logic_error("direct"); });
    direct.enqueue([&] { ++ran; throw 1; });
    direct.enqueue([&] { ++ran; });
    pool.shutdown();
    LSX_EXPECT_EQ(ran.load(), 3);
}

LSX_TEST(Scheduler, WorkerStopStillWaitsForExternalShutdown) {
    std::promise<void> requested, release;
    auto gate = release.get_future();
    auto started = requested.get_future();
    Thread::Scheduler sched;
    sched.scheduleOnce(0, [&] {
        sched.shutdown();
        requested.set_value();
        gate.wait_for(3s);
    });
    LSX_EXPECT_TRUE(started.wait_for(2s) == std::future_status::ready);
    auto a = std::async(std::launch::async, [&] { sched.shutdown(); });
    auto b = std::async(std::launch::async, [&] { sched.shutdown(); });
    const auto waiting_a = a.wait_for(40ms);
    const auto waiting_b = b.wait_for(40ms);
    release.set_value();
    a.get();
    b.get();
    LSX_EXPECT_EQ(waiting_a, std::future_status::timeout);
    LSX_EXPECT_EQ(waiting_b, std::future_status::timeout);

    std::promise<void> reuse;
    auto completed = reuse.get_future();
    sched.scheduleOnce(0, [&] { reuse.set_value(); });
    const auto result = completed.wait_for(2s);
    sched.shutdown();
    LSX_EXPECT_EQ(result, std::future_status::ready);
}

LSX_TEST(ThreadPool, ShutdownFromWorkerDoesNotDeadlock) {
    Thread::ThreadPool pool(2);
    auto done = pool.enqueue([&] {
        pool.shutdown();
        return 7;
    });
    LSX_EXPECT_TRUE(done.wait_for(2s) == std::future_status::ready);
    LSX_EXPECT_EQ(done.get(), 7);
    pool.shutdown();
}

LSX_TEST(ThreadPool, SubmitPendingAndWaitIdle) {
    Thread::ThreadPool pool(2);
    auto f1 = pool.submit([](int a, int b) { return a + b; }, 19, 23);
    auto f2 = pool.submit([] {
        throw std::runtime_error("boom");
    });
    pool.waitIdle();
    LSX_EXPECT_EQ(pool.pendingTasks(), 0u);
    LSX_EXPECT_EQ(f1.get(), 42);
    bool threw = false;
    try { f2.get(); } catch (const std::runtime_error&) { threw = true; }
    LSX_EXPECT_TRUE(threw);

    // Calling waitIdle from worker thread must throw instead of deadlocking.
    auto selfGuard = pool.submit([&pool] {
        bool caught = false;
        try { pool.waitIdle(); } catch (const std::logic_error&) { caught = true; }
        return caught;
    });
    LSX_EXPECT_TRUE(selfGuard.get());
    pool.shutdown();
    bool stoppedThrew = false;
    try { (void)pool.submit([] { return 1; }); } catch (const std::runtime_error&) { stoppedThrew = true; }
    LSX_EXPECT_TRUE(stoppedThrew);
}

LSX_TEST(Scheduler, CancelTaskByIdAndRapidShutdown) {
    Thread::Scheduler scheduler;
    std::atomic<int> onceHits{0};
    const auto id = scheduler.scheduleOnceWithId(200, [&] { ++onceHits; });
    LSX_EXPECT_TRUE(id != Thread::Scheduler::kInvalidTaskId);
    LSX_EXPECT_TRUE(scheduler.cancel(id));
    LSX_EXPECT_TRUE(!scheduler.cancel(Thread::Scheduler::kInvalidTaskId));
    std::this_thread::sleep_for(260ms);
    LSX_EXPECT_EQ(onceHits.load(), 0);

    std::atomic<int> ticks{0};
    const auto pid = scheduler.schedulePeriodicWithId(20, [&] { ++ticks; });
    LSX_EXPECT_TRUE(pid != Thread::Scheduler::kInvalidTaskId);
    std::this_thread::sleep_for(70ms);
    LSX_EXPECT_TRUE(scheduler.cancel(pid));
    scheduler.shutdown();
    const int after = ticks.load();
    LSX_EXPECT_TRUE(after >= 1);
}
