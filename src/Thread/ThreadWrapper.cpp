#include "ThreadWrapper.h"

#include <iostream>

namespace LSX_LIB::Thread
{
    ThreadWrapper::ThreadWrapper() = default;

    ThreadWrapper::~ThreadWrapper()
    {
        stop();
        // 工作者独立持有控制块和任务，自析构后仍能完成退出。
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
        std::unique_lock<std::mutex> lock(control_->mtx_);
        if (!task_ || control_->state_ == ThreadState::RUNNING || control_->state_ == ThreadState::PAUSED)
            return;
        if (worker_.joinable())
        {
            lock.unlock();
            worker_.join();
            lock.lock();
        }

        const auto previous_state = control_->state_.load();
        const auto previous_stop = control_->stopFlag_.load();
        control_->stopFlag_.store(false);
        control_->pauseFlag_.store(false);
        control_->state_.store(ThreadState::RUNNING);
        try
        {
            worker_ = std::thread([identity = this, control = control_, task = task_] {
                current_worker_ = identity;
                threadFunc(*control, *task);
            });
        }
        catch (...)
        {
            control_->stopFlag_.store(previous_stop);
            control_->state_.store(previous_state);
            throw;
        }
    }

    void ThreadWrapper::requestStop()
    {
        {
            std::lock_guard<std::mutex> lock(control_->mtx_);
            control_->stopFlag_.store(true);
            control_->pauseFlag_.store(false);
        }
        control_->cv_.notify_all();
    }

    void ThreadWrapper::stop()
    {
        if (current_worker_ == this)
        {
            requestStop();
            std::lock_guard<std::mutex> lock(control_->mtx_);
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
            std::lock_guard<std::mutex> lock(control_->mtx_);
            control_->state_.store(ThreadState::STOPPED);
            finished.swap(task_);
        }
    }

    void ThreadWrapper::pause()
    {
        std::lock_guard<std::mutex> lock(control_->mtx_);
        if (control_->state_ == ThreadState::RUNNING && !control_->stopFlag_)
        {
            control_->pauseFlag_.store(true);
            control_->state_.store(ThreadState::PAUSED);
        }
    }

    void ThreadWrapper::resume()
    {
        std::lock_guard<std::mutex> lock(control_->mtx_);
        if (control_->pauseFlag_)
        {
            control_->pauseFlag_.store(false);
            control_->state_.store(ThreadState::RUNNING);
            control_->cv_.notify_all();
        }
    }

    void ThreadWrapper::restart(bool)
    {
        if (current_worker_ == this) return;
        std::lock_guard<std::mutex> lifecycle(lifecycle_mutex_);
        std::shared_ptr<std::function<void()>> saved;
        {
            std::lock_guard<std::mutex> lock(control_->mtx_);
            saved = task_;
        }
        stopLocked();
        {
            std::lock_guard<std::mutex> lock(control_->mtx_);
            if (!task_) task_ = std::move(saved);
        }
        startLocked();
    }

    bool ThreadWrapper::waitForStop(std::chrono::milliseconds delay)
    {
        std::unique_lock<std::mutex> lock(control_->mtx_);
        return control_->cv_.wait_for(lock, delay, [this] { return control_->stopFlag_.load(); });
    }

    void ThreadWrapper::threadFunc(Control& control, const std::function<void()>& task)
    {
        {
            std::unique_lock<std::mutex> lock(control.mtx_);
            control.cv_.wait(lock, [&control] { return !control.pauseFlag_ || control.stopFlag_; });
        }

        try
        {
            if (!control.stopFlag_) task();
        }
        catch (const std::exception& e)
        {
            std::cerr << "[LIBLSX] Task execution failed: " << e.what() << '\n';
            control.stopFlag_.store(true);
        }
        catch (...)
        {
            std::cerr << "[LIBLSX] Task execution failed with unknown error.\n";
            control.stopFlag_.store(true);
        }

        std::lock_guard<std::mutex> lock(control.mtx_);
        control.pauseFlag_.store(false);
        control.state_.store(ThreadState::STOPPED);
    }
} // namespace LSX_LIB::Thread
