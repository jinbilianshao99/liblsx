/**
 * @file example_thread.cpp
 * @brief LIBLSX Thread 模块使用示例
 *
 * 演示内容：
 *   1. ThreadWrapper —— 单线程封装：绑定任务、启动、暂停、恢复、停止、重启
 *   2. Scheduler    —— 任务调度器：一次性延迟任务 + 周期性任务
 *   3. ThreadPool   —— 线程池：提交带返回值/参数的任务，用 std::future 取结果
 *   4. ICommunicator —— 示例队列：发送消息、关闭、排空及等待接收线程退出
 *
 * 关键点：
 *   - ThreadWrapper 绑定的任务执行完就退出；周期任务要在任务函数内部循环，
 *     并配合 isStopRequested() 响应停止（stop() 会 join，任务不退出则一直等）。
 *   - Scheduler 为每个任务开一个线程，适合少量独立延迟或周期任务；
 *     定时器数量多时用 Timer 模块的 TimerWheel（一个线程驱动所有定时器）。
 */

#include "example_check.h"
#include "example_thread_queue.h"

#include "Thread/ThreadWrapper.h"   // 单线程封装
#include "Thread/Scheduler.h"       // 任务调度器
#include "Thread/ThreadPool.h"      // 线程池

#include <atomic>
#include <chrono>
#include <future>
#include <iostream>
#include <string>
#include <thread>

namespace th = LSX_LIB::Thread;

// ---------------------------------------------------------------------------
// 演示 1：ThreadWrapper —— 单线程的生命周期管理
// ---------------------------------------------------------------------------
static void demo_thread_wrapper()
{
    std::cout << "\n===== 演示 1：ThreadWrapper 线程生命周期 =====\n";

    using namespace std::chrono_literals;
    std::atomic<int> runs{0}, counter{0};
    std::promise<void> entered, restarted;
    auto first = entered.get_future();
    auto second = restarted.get_future();
    th::ThreadWrapper worker;
    // pause/resume 不会强行挂起正在执行的代码，在循环检查点协作暂停和退出。
    worker.setTask([&] {
        if (++runs == 1) entered.set_value();
        else restarted.set_value();
        while (!worker.isStopRequested()) {
            if (worker.getState() != th::ThreadState::PAUSED) ++counter;
            std::this_thread::sleep_for(2ms);
        }
    });
    worker.start();
    example::check(first.wait_for(2s) == std::future_status::ready, "首次进入任务");
    worker.pause();
    const auto paused = worker.getState();
    worker.resume();
    const auto resumed = worker.getState();
    worker.restart(); // 先请求停止并等待旧任务退出，再运行同一任务
    example::check(second.wait_for(2s) == std::future_status::ready, "重启任务");
    worker.stop();
    example::check(paused == th::ThreadState::PAUSED && resumed == th::ThreadState::RUNNING &&
                   worker.getState() == th::ThreadState::STOPPED && runs == 2,
                   "线程启动、暂停、恢复、重启和停止");
    std::cout << "  [main] 线程已停止，最终计数 " << counter.load() << "\n";
}

// ---------------------------------------------------------------------------
// 演示 2：Scheduler —— 一次性 + 周期性任务
// ---------------------------------------------------------------------------
static void demo_scheduler()
{
    std::cout << "\n===== 演示 2：Scheduler 任务调度 =====\n";

    // 一次性任务：延迟 200ms 执行一次，内部起一个独立线程。
    std::atomic<int> once{0}, periodic{0};
    std::promise<void> ready, twice;
    auto done = ready.get_future();
    auto repeated = twice.get_future();
    th::Scheduler sched;
    sched.scheduleOnce(200, [&] {
        ++once;
        ready.set_value();
        std::cout << "  [once] 200ms 后执行了一次\n";
    });

    // 周期任务：每 300ms 执行一次。任务函数无需自己写循环，
    // Scheduler 会反复调用，直到 shutdown()。
    sched.schedulePeriodic(300, [&] {
        if (++periodic == 2) twice.set_value();
    });

    example::check(done.wait_for(std::chrono::seconds(2)) == std::future_status::ready &&
                   repeated.wait_for(std::chrono::seconds(2)) == std::future_status::ready,
                   "调度任务按期完成");
    sched.shutdown();
    example::check(once == 1 && periodic >= 2, "一次性与周期调度");                     // 停止所有任务并等待线程退出
    std::cout << "  [main] 调度器已关闭\n";
}

// ---------------------------------------------------------------------------
// 演示 3：ThreadPool —— 提交任务并取回结果
// ---------------------------------------------------------------------------
static void demo_thread_pool()
{
    std::cout << "\n===== 演示 3：ThreadPool 并发任务 =====\n";

    std::atomic<bool> delivered{false};
    th::ThreadPool pool(4);               // 4 个工作线程

    // 提交带参数、带返回值的任务，返回 std::future
    auto f1 = pool.enqueue([](int a, int b) { return a + b; }, 3, 4);
    auto f2 = pool.enqueue([](const std::string& s) { return s.size(); },
                           std::string("hello"));

    auto report = pool.enqueue([]() { std::cout << "  [pool] 一个无返回值的任务\n"; });
    th::IThreadPool& direct = pool;
    direct.enqueue([&] { delivered = true; });
    auto failed = pool.enqueue([] { throw std::logic_error("任务异常通过 future 传递"); });
    pool.requestStop();                    // 停止接收新任务，已提交任务继续执行

    report.get();
    bool caught = false;
    try { failed.get(); } catch (const std::logic_error&) { caught = true; }
    example::check(caught, "future 取回任务异常");
    example::check(f1.get() == 7 && f2.get() == 5, "线程池任务返回值");
    example::check(!pool.enqueue([] { return 0; }).valid(), "停止请求后拒绝新任务");

    pool.shutdown();                      // 等待所有工作线程退出
    example::check(delivered.load(), "直接任务也已排空");
}

// ---------------------------------------------------------------------------
// 演示 4：ICommunicator —— 显式关闭队列，等待接收线程排空
// ---------------------------------------------------------------------------
static void demo_communicator()
{
    std::cout << "\n===== 演示 4：ICommunicator 消息队列 =====\n";
    std::string received;
    example::SimpleQueueCommunicator messages;
    messages.registerHandler([&](const std::string& text) { received += text; });
    messages.postMessage("Hello");
    messages.postMessage("Goodbye");
    std::thread receiver([&] { messages.receive(); });
    messages.close();
    receiver.join(); // 只有接收线程修改 received，汇合后再读取。
    messages.postMessage("ignored");
    messages.receive(); // 关闭后的空队列应立即返回。
    example::check(received == "HelloGoodbye", "按序排空队列并拒绝关闭后投递");
}

int main() try
{
    demo_thread_wrapper();
    demo_scheduler();
    demo_thread_pool();
    demo_communicator();
    return 0;
}
catch (const std::exception& error)
{
    return example::fail(error);
}
