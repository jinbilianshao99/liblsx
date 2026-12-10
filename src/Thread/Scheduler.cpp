#include "Scheduler.h"

#include <algorithm>
#include <chrono>
#include <iostream>

namespace LSX_LIB::Thread
{
    void Scheduler::scheduleOnce(int delayMs, std::function<void()> func)
    {
        if (func) schedule(delayMs, 0, std::move(func));
    }

    void Scheduler::schedulePeriodic(int intervalMs, std::function<void()> func)
    {
        if (intervalMs > 0 && func) schedule(0, intervalMs, std::move(func));
    }

    void Scheduler::schedule(int delayMs, int intervalMs, std::function<void()> func)
    {
        auto worker = std::make_shared<ThreadWrapper>();
        auto tasks = tasks_;
        worker->setTask([weak_worker = std::weak_ptr<ThreadWrapper>(worker),
                         weak_tasks = std::weak_ptr<Tasks>(tasks), delayMs, intervalMs,
                         callback = std::move(func)]() mutable {
            const auto running = weak_worker.lock();
            if (!running) return;

            if (!running->waitForStop(std::chrono::milliseconds(delayMs)))
            {
                do
                {
                    try
                    {
                        callback();
                    }
                    catch (const std::exception& e)
                    {
                        std::cerr << "[LIBLSX] Scheduled task execution failed: " << e.what() << '\n';
                    }
                    catch (...)
                    {
                        std::cerr << "[LIBLSX] Scheduled task execution failed with unknown error.\n";
                    }
                }
                while (intervalMs > 0 && !running->waitForStop(std::chrono::milliseconds(intervalMs)));
            }

            callback = {};
            if (const auto tasks = weak_tasks.lock())
            {
                std::lock_guard<std::mutex> lock(tasks->mutex);
                // 本地引用让包装器在离开锁后才析构。
                const auto it = std::find(tasks->active.begin(), tasks->active.end(), running);
                if (it != tasks->active.end()) tasks->active.erase(it);
            }
        });

        std::lock_guard<std::mutex> lock(tasks->mutex);
        tasks->active.push_back(worker);
        try
        {
            worker->start();
        }
        catch (...)
        {
            tasks->active.pop_back();
            throw;
        }
    }

    void Scheduler::shutdown()
    {
        std::vector<std::shared_ptr<ThreadWrapper>> active;
        {
            std::lock_guard<std::mutex> lock(tasks_->mutex);
            active.swap(tasks_->active);
        }
        // 回调可能调用调度器，释放任务列表锁后再等待线程。
        for (const auto& worker : active)
            worker->stop();
    }
}
