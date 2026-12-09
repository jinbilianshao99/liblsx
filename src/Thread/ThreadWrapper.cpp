#include "ThreadWrapper.h"

#include <iostream>

namespace LSX_LIB::Thread
{
    ThreadWrapper::ThreadWrapper()
        : stopFlag_(false), pauseFlag_(false), state_(ThreadState::INIT)
    {}

    ThreadWrapper::~ThreadWrapper()
    {
        stop();
        // 任务可能持有包装器的最后一个引用。任务所有者在工作循环
        // 已停止访问对象后才释放，因此此处可以回收自身线程句柄。
        if (current_worker_ == this && worker_.joinable())
            worker_.detach();
    }

    void ThreadWrapper::start(bool)
    {
        if (current_worker_ == this) return;
        std::lock_guard<std::mutex> lock(lifecycle_mutex_);
        startLocked();
    }

    void ThreadWrapper::startLocked()
    {
        std::unique_lock<std::mutex> lock(mtx_);
        if (!task_ || state_ == ThreadState::RUNNING || state_ == ThreadState::PAUSED)
            return;
        if (worker_.joinable())
        {
            lock.unlock();
            worker_.join();
            lock.lock();
        }

        worker_ = std::thread([this, task = task_] {
            current_worker_ = this;
            threadFunc(*task);
        });
        stopFlag_.store(false);
        pauseFlag_.store(false);
        state_.store(ThreadState::RUNNING);
    }

    void ThreadWrapper::requestStop()
    {
        {
            std::lock_guard<std::mutex> lock(mtx_);
            stopFlag_.store(true);
            pauseFlag_.store(false);
        }
        cv_.notify_all();
    }

    void ThreadWrapper::stop()
    {
        if (current_worker_ == this)
        {
            requestStop();
            std::lock_guard<std::mutex> lock(mtx_);
            task_.reset(); // 当前工作线程仍持有运行中的任务。
            return;
        }
        std::lock_guard<std::mutex> lock(lifecycle_mutex_);
        stopLocked();
    }

    void ThreadWrapper::stopLocked()
    {
        requestStop();
        if (worker_.joinable()) worker_.join();

        std::shared_ptr<std::function<void()>> finished;
        {
            std::lock_guard<std::mutex> lock(mtx_);
            state_.store(ThreadState::STOPPED);
            finished.swap(task_);
        }
    }

    void ThreadWrapper::pause()
    {
        std::lock_guard<std::mutex> lock(mtx_);
        if (state_ == ThreadState::RUNNING && !stopFlag_)
        {
            pauseFlag_.store(true);
            state_.store(ThreadState::PAUSED);
        }
    }

    void ThreadWrapper::resume()
    {
        std::lock_guard<std::mutex> lock(mtx_);
        if (pauseFlag_)
        {
            pauseFlag_.store(false);
            state_.store(ThreadState::RUNNING);
            cv_.notify_all();
        }
    }

    void ThreadWrapper::restart(bool)
    {
        if (current_worker_ == this) return;
        std::lock_guard<std::mutex> lifecycle(lifecycle_mutex_);
        std::shared_ptr<std::function<void()>> saved;
        {
            std::lock_guard<std::mutex> lock(mtx_);
            saved = task_;
        }
        stopLocked();
        {
            std::lock_guard<std::mutex> lock(mtx_);
            if (!task_) task_ = std::move(saved);
        }
        startLocked();
    }

    bool ThreadWrapper::waitForStop(std::chrono::milliseconds delay)
    {
        std::unique_lock<std::mutex> lock(mtx_);
        return cv_.wait_for(lock, delay, [this] { return stopFlag_.load(); });
    }

    void ThreadWrapper::threadFunc(const std::function<void()>& task)
    {
        {
            std::unique_lock<std::mutex> lock(mtx_);
            cv_.wait(lock, [this] { return !pauseFlag_ || stopFlag_; });
        }

        try
        {
            if (!stopFlag_) task();
        }
        catch (const std::exception& e)
        {
            std::cerr << "[LIBLSX] Task execution failed: " << e.what() << '\n';
            requestStop();
        }
        catch (...)
        {
            std::cerr << "[LIBLSX] Task execution failed with unknown error.\n";
            requestStop();
        }

        std::lock_guard<std::mutex> lock(mtx_);
        pauseFlag_.store(false);
        state_.store(ThreadState::STOPPED);
    }
} // namespace LSX_LIB::Thread
