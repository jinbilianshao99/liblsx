#include "Scheduler.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <iostream>

namespace LSX_LIB::Thread
{
    namespace
    {
        Scheduler::TaskId allocateTaskId() noexcept
        {
            static std::atomic<Scheduler::TaskId> next{1};
            auto id = next.load(std::memory_order_relaxed);
            while (id != 0)
            {
                if (next.compare_exchange_weak(id, id + 1, std::memory_order_relaxed))
                    return id;
            }
            return Scheduler::kInvalidTaskId;
        }
    } // namespace

    void Scheduler::scheduleOnce(int delayMs, std::function<void()> func)
    {
        (void)scheduleOnceWithId(delayMs, std::move(func));
    }

    Scheduler::TaskId Scheduler::scheduleOnceWithId(int delayMs, std::function<void()> func)
    {
        if (!func) return kInvalidTaskId;
        return schedule(delayMs, 0, std::move(func));
    }

    void Scheduler::schedulePeriodic(int intervalMs, std::function<void()> func)
    {
        (void)schedulePeriodicWithId(intervalMs, std::move(func));
    }

    Scheduler::TaskId Scheduler::schedulePeriodicWithId(int intervalMs, std::function<void()> func)
    {
        if (intervalMs <= 0 || !func) return kInvalidTaskId;
        return schedule(0, intervalMs, std::move(func));
    }

    Scheduler::TaskId Scheduler::schedule(int delayMs, int intervalMs, std::function<void()> func)
    {
        const TaskId id = allocateTaskId();
        if (id == kInvalidTaskId) return kInvalidTaskId;

        auto worker = std::make_shared<ThreadWrapper>();
        auto entry = std::make_shared<Entry>();
        entry->id = id;
        entry->worker = worker;
        // 即使新线程先看到停止请求，也必须执行下面的释放和注销步骤。
        // waitForStop 决定是否执行用户回调；它在零延迟时同样检查停止标志。
        worker->control_->schedulerDispatch_ = true;
        auto tasks = tasks_;
        worker->setTask([weak_entry = std::weak_ptr<Entry>(entry),
                         weak_tasks = std::weak_ptr<Tasks>(tasks), delayMs, intervalMs,
                         callback = std::move(func)]() mutable {
            const auto running_entry = weak_entry.lock();
            if (!running_entry) return;
            const auto running = running_entry->worker;

            struct WorkerGuard
            {
                std::weak_ptr<Tasks> weak_tasks;
                std::shared_ptr<Entry> entry;
                ~WorkerGuard()
                {
                    if (const auto t = weak_tasks.lock())
                    {
                        std::lock_guard<std::mutex> lock(t->mutex);
                        const auto it = std::find(t->active.begin(), t->active.end(), entry);
                        if (it != t->active.end()) t->active.erase(it);
                        if (t->live_workers > 0) --t->live_workers;
                        if (t->live_workers == 0) t->cv_done.notify_all();
                    }
                }
            } guard{weak_tasks, running_entry};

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

            // 回调捕获对象在注销与减少 live_workers 前释放。
            callback = {};
        });

        {
            std::lock_guard<std::mutex> lock(tasks->mutex);
            if (tasks->shutting_down) return kInvalidTaskId;
            tasks->active.push_back(entry);
            ++tasks->live_workers;
        }

        // 不持有 tasks->mutex 启动线程，防止锁序反转；用 entry->start_mutex 与 cancel/shutdown 同步。
        bool started = false;
        try
        {
            std::lock_guard<std::mutex> start_lock(entry->start_mutex);
            if (!entry->cancelled)
            {
                worker->start();
                started = true;
            }
        }
        catch (...)
        {
            std::lock_guard<std::mutex> lock(tasks->mutex);
            const auto it = std::find(tasks->active.begin(), tasks->active.end(), entry);
            if (it != tasks->active.end()) tasks->active.erase(it);
            if (tasks->live_workers > 0) --tasks->live_workers;
            if (tasks->live_workers == 0) tasks->cv_done.notify_all();
            throw;
        }

        if (!started)
        {
            std::lock_guard<std::mutex> lock(tasks->mutex);
            const auto it = std::find(tasks->active.begin(), tasks->active.end(), entry);
            if (it != tasks->active.end()) tasks->active.erase(it);
            if (tasks->live_workers > 0) --tasks->live_workers;
            if (tasks->live_workers == 0) tasks->cv_done.notify_all();
            return kInvalidTaskId;
        }
        return id;
    }

    bool Scheduler::cancel(TaskId id)
    {
        if (id == kInvalidTaskId) return false;
        std::shared_ptr<Entry> target;
        {
            std::lock_guard<std::mutex> lock(tasks_->mutex);
            const auto it = std::find_if(tasks_->active.begin(), tasks_->active.end(),
                                         [id](const auto& e) { return e->id == id; });
            if (it == tasks_->active.end()) return false;
            target = *it;
        }
        {
            std::lock_guard<std::mutex> start_lock(target->start_mutex);
            target->cancelled = true;
            target->worker->requestStop();
        }
        return true;
    }

    void Scheduler::shutdown()
    {
        auto tasks = tasks_;
        {
            // 工作线程不能等待正在 join 它的外部调用者，也不能相互 join。
            std::lock_guard<std::mutex> lock(tasks->mutex);
            const auto self = [](const auto& entry) {
                return entry->worker->control_.get() == ThreadWrapper::current_control_;
            };
            if (std::any_of(tasks->stopping.begin(), tasks->stopping.end(), self))
                return; // 外部调用者已向整组发送停止请求。
            if (std::any_of(tasks->active.begin(), tasks->active.end(), self))
            {
                for (const auto& entry : tasks->active) entry->worker->requestStop();
                return; // active 仍可被外部 shutdown 找到，直至回调真正退出。
            }
        }
        std::vector<std::shared_ptr<Entry>> finished;
        std::lock_guard<std::mutex> join(tasks->join_mutex);
        {
            std::lock_guard<std::mutex> lock(tasks->mutex);
            tasks->shutting_down = true;
            tasks->stopping.swap(tasks->active);
        }
        for (const auto& entry : tasks->stopping)
        {
            std::lock_guard<std::mutex> start_lock(entry->start_mutex);
            entry->cancelled = true;
            entry->worker->requestStop();
        }
        // 仅汇合线程。任务闭包在工作线程中先释放，包装器由 finished 在解锁后析构。
        for (const auto& entry : tasks->stopping)
            if (entry->worker->worker_.joinable()) entry->worker->worker_.join();
        {
            std::unique_lock<std::mutex> lock(tasks->mutex);
            // 确保任何在 start_mutex 之前进入/刚退出或已 detach 的工作线程也已完全退出。
            tasks->cv_done.wait(lock, [&tasks] { return tasks->live_workers == 0; });
            finished.swap(tasks->stopping);
            tasks->shutting_down = false;
        }
    }
}
