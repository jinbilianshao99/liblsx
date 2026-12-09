#include "Scheduler.h"
#include <chrono>
#include <iostream> // 用于可能的错误/调试输出
#include <algorithm> // 用于清理已完成的任务
#include <vector>    // 显式包含 vector

namespace LSX_LIB::Thread
{
    void Scheduler::scheduleOnce(int delayMs, std::function<void()> func)
    {
        // 创建一个 ThreadWrapper 来执行一次性延迟任务
        auto tw = std::make_shared<ThreadWrapper>();

        // 绑定任务：先等待指定时间，然后执行实际任务
        // 捕获 tw 智能指针，以延长其生命周期至 lambda 执行完毕
        tw->setTask([delayMs, func, tw]()
        {
            if (!tw->waitForStop(std::chrono::milliseconds(delayMs)))
            {
                try
                {
                    func(); // 执行用户任务
                }
                catch (const std::exception& e)
                {
                    std::cerr << "[LIBLSX] Scheduled task execution failed: " << e.what() << std::endl;
                } catch (...)
                {
                    std::cerr << "[LIBLSX] Scheduled task execution failed with unknown error." << std::endl;
                }
            }
            // 任务执行完毕（或被停止），可以在 Scheduler 中清理
            // 这里不直接清理，由 shutdown 或定期清理机制处理已停止的任务
        });

        std::lock_guard<std::mutex> lk(tasks_mtx_);
        tasks_.push_back(tw);
        tw->start();

    }

    void Scheduler::schedulePeriodic(int intervalMs, std::function<void()> func)
    {
        // 创建一个 ThreadWrapper 来执行周期性任务
        auto tw = std::make_shared<ThreadWrapper>();

        // 绑定任务：在无限循环中执行任务并等待指定间隔
        // 注意：退出循环的条件是 ThreadWrapper 接收到停止请求
        // 捕获 tw 智能指针，以延长其生命周期
        tw->setTask([intervalMs, func, tw]()
        {
            // 周期任务的循环：以停止请求为退出条件。
            // 不能检查 getState() == STOPPED——该状态在 stop() join 完成后才写入，
            // 在任务循环里等它会造成任务与 stop() 互相等待的死锁。
            while (!tw->isStopRequested())
            {
                // 在执行任务前检查是否被暂停
                // ThreadWrapper 的 threadFunc 会在 task_() 调用前处理暂停
                // 所以这里不需要额外的暂停检查，调用 func() 即可

                try
                {
                    func(); // 执行用户任务
                }
                catch (const std::exception& e)
                {
                    std::cerr << "[LIBLSX] Periodic task execution failed: " << e.what() << std::endl;
                    // 周期任务失败是否停止取决于需求，这里选择继续
                } catch (...)
                {
                    std::cerr << "[LIBLSX] Periodic task execution failed with unknown error." << std::endl;
                    // 选择继续
                }

                if (tw->waitForStop(std::chrono::milliseconds(intervalMs))) break;
            }
            // 周期任务结束（因停止请求）
        });

        std::lock_guard<std::mutex> lk(tasks_mtx_);
        tasks_.push_back(tw);
        tw->start();

    }

    void Scheduler::shutdown()
    {
        // 锁内只把任务列表搬出来；stop()/join() 必须在锁外执行——
        // 周期任务回调里若调 scheduleOnce/Periodic（要拿 tasks_mtx_）会与持锁
        // join 形成死锁；持锁等待线程结束也会阻塞新任务提交。
        std::vector<std::shared_ptr<ThreadWrapper>> tasks;
        {
            std::lock_guard<std::mutex> lk(tasks_mtx_);
            tasks.swap(tasks_);
        }
        for (auto& tw : tasks)
        {
            if (tw) tw->stop();   // 无锁状态下等待线程结束
        }
    }
}
