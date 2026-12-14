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
        // 即使新线程先看到停止请求，也必须执行下面的释放和注销步骤。
        // waitForStop 决定是否执行用户回调；它在零延迟时同样检查停止标志。
        worker->control_->schedulerDispatch_ = true;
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
        if (!tasks->stopping.empty()) return;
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
        auto tasks = tasks_;
        {
            // 工作线程不能等待正在 join 它的外部调用者，也不能相互 join。
            std::lock_guard<std::mutex> lock(tasks->mutex);
            const auto self = [](const auto& task) {
                return task.get() == ThreadWrapper::current_worker_;
            };
            if (std::any_of(tasks->stopping.begin(), tasks->stopping.end(), self))
                return; // 外部调用者已向整组发送停止请求。
            if (std::any_of(tasks->active.begin(), tasks->active.end(), self))
            {
                for (const auto& worker : tasks->active) worker->requestStop();
                return; // active 仍可被外部 shutdown 找到，直至回调真正退出。
            }
        }
        std::vector<std::shared_ptr<ThreadWrapper>> finished;
        std::lock_guard<std::mutex> join(tasks->join_mutex);
        {
            std::lock_guard<std::mutex> lock(tasks->mutex);
            tasks->stopping.swap(tasks->active);
            for (const auto& worker : tasks->stopping) worker->requestStop();
        }
        // 仅汇合线程。任务闭包在工作线程中先释放，包装器由 finished 在解锁后析构。
        for (const auto& worker : tasks->stopping)
            if (worker->worker_.joinable()) worker->worker_.join();
        {
            std::lock_guard<std::mutex> lock(tasks->mutex);
            finished.swap(tasks->stopping);
        }
    }
}
