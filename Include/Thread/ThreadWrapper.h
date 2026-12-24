/**
 * @file ThreadWrapper.h
 * @brief C++ 单线程封装类
 * @details 定义了 LSX_LIB::Thread 命名空间下的 ThreadWrapper 类，
 * 这是一个用于封装和管理单个 C++ 标准线程的类。
 * 它提供了线程生命周期管理（启动、停止、暂停、恢复）和状态跟踪的功能。
 * 用户可以通过 `setTask` 方法绑定一个可调用对象作为线程的执行任务，
 * 并通过 `start` 方法启动线程。类内部使用原子标志和条件变量来实现线程的停止、暂停和恢复控制，
 * 并使用互斥锁保护共享资源。禁止拷贝和移动，以确保线程资源的唯一性。
 * 包含了未来扩展的线程池和线程间通信接口的占位。
 * @author 连思鑫（liansixin）
 * @date 2025-5-7
 * @version 1.0
 *
 * ### 核心功能
 * - **线程封装**: 封装 `std::thread` 对象，简化线程管理。
 * - **任务绑定**: 支持绑定任意可调用对象作为线程任务。
 * - **生命周期控制**: 提供 `start`, `stop`, `pause`, `resume`, `restart` 方法控制线程。
 * - **状态跟踪**: 使用 `ThreadState` 枚举和原子变量跟踪线程状态。
 * - **优雅停止**: 通过原子标志和条件变量实现可控的停止机制。
 * - **暂停/恢复**: 利用条件变量实现线程的暂停和恢复功能。
 * - **资源管理**: 使用 RAII 模式和禁止拷贝确保线程资源的正确管理。
 * - **线程安全**: 使用互斥锁和原子变量保证内部状态和操作的线程安全。
 * - **扩展接口**: 包含未来集成线程池和线程间通信的占位接口。
 *
 * ### 使用示例
 *
 * @code
 * #include "Thread/ThreadWrapper.h"
 * #include <chrono>
 * #include <iostream>
 * #include <thread>
 *
 * int main() {
 *     using namespace std::chrono_literals;
 *     LSX_LIB::Thread::ThreadWrapper worker;
 *     worker.setTask([&worker] {
 *         while (!worker.isStopRequested()) {
 *             std::cout << "处理一批数据\n";
 *             std::this_thread::sleep_for(20ms);
 *         }
 *     });
 *     worker.start();
 *     std::this_thread::sleep_for(100ms);
 *     worker.stop();
 * }
 * @endcode
 *
 * ### 注意事项
 * - **任务实现**: 长时间运行的任务可定期检查 `isStopRequested()`。单次任务结束后会自动退出。暂停只会推迟尚未开始的任务，正在执行的用户代码会继续运行。
 * - **线程安全**: `ThreadWrapper` 类内部通过互斥锁和原子变量保证了自身的线程安全。但是，如果绑定的任务函数访问共享资源，任务函数本身需要自行处理同步问题。
 * - **拷贝/移动**: 线程对象不可拷贝或移动。需要转移所有权时可使用智能指针。
 * - 工作线程由 ThreadWrapper 管理。旧的 detached 参数仍可传入，stop 会等待线程退出。
 * - **占位接口**: `threadPool_` 和 `communicator_` 成员变量以及相关的 `set` 方法是占位符，当前 `ThreadWrapper` 的核心功能不依赖于它们。
 * - **异常处理**: 未捕获的任务异常会被记录，线程随后退出。
 */

//
// Created by admin on 2025/5/7.
//

#ifndef THREADWRAPPER_H
#define THREADWRAPPER_H
#pragma once
// 包含全局错误锁头文件
#include "DataTransfer/GlobalErrorMutex.h"
// 包含 LIBLSX::LockManager::LockGuard 头文件
#include "LockManager/LockGuard.h"

#include <utility>
#include <thread> // 包含 std::thread
#include <mutex> // 包含 std::mutex
#include <condition_variable> // 包含 std::condition_variable
#include <atomic> // 包含 std::atomic
#include <functional> // 包含 std::function, std::bind
#include <chrono>
#include <memory> // 包含 std::shared_ptr
#include "ThreadState.h" // 包含 ThreadState 枚举定义
#include "IThreadPool.h" // 包含 IThreadPool 接口定义 (占位)
#include "ICommunicator.h" // 包含 ICommunicator 接口定义 (占位)

/**
 * @brief LSX 库的根命名空间。
 */
namespace LSX_LIB
{
    /**
     * @brief 线程相关的命名空间。
     * 包含线程管理和线程间通信相关的类和工具。
     */
    namespace Thread
    {
        /**
         * @brief C++ 单线程封装类。
         * 封装 std::thread，提供线程的生命周期管理（启动、停止、暂停、恢复）和状态跟踪功能。
         * 支持绑定可调用对象作为线程任务，并使用原子标志和条件变量实现线程控制。
         */
        class ThreadWrapper
        {
        public:
            /**
             * @brief 构造函数。
             * 初始化 ThreadWrapper 对象，设置原子标志和状态的初始值。
             * 不创建或启动线程。
             */
            ThreadWrapper();

            /**
             * @brief 析构函数。
             * 在对象销毁时请求停止。从外部销毁会等待线程退出，从工作线程销毁则由工作线程完成退出。
             */
            ~ThreadWrapper();

            // 禁止拷贝构造函数和赋值运算符，线程对象不可拷贝，因为线程句柄是唯一的资源。
            /**
             * @brief 禁用拷贝构造函数。
             */
            ThreadWrapper(const ThreadWrapper&) = delete;
            /**
             * @brief 禁用赋值运算符。
             */
            ThreadWrapper& operator=(const ThreadWrapper&) = delete;

            /**
             * @brief 禁用移动构造函数。
             */
            ThreadWrapper(ThreadWrapper&&) = delete;
            /**
             * @brief 禁用移动赋值运算符。
             */
            ThreadWrapper& operator=(ThreadWrapper&&) = delete;

            /**
             * @brief 绑定要在此线程中执行的任务。
             * 将一个可调用对象及其参数绑定到 ThreadWrapper 内部，作为线程启动后要执行的任务。
             * 只能在线程未运行时调用。在旧任务已 STOPPED、外部 stop/restart 仍等待旧线程退出时，
             * 新绑定不会被旧线程的清理覆盖。
             *
             * @tparam F 可调用对象类型。
             * @tparam Args 可调用对象的参数类型。
             * @param f 要执行的可调用对象。
             * @param args 可调用对象的参数。
             */
            template <typename F, typename... Args>
            void setTask(F&& f, Args&&... args)
            {
                // 用户代码（构造、复制以及旧闭包的析构）均在控制锁外执行。
                auto next = std::make_shared<std::function<void()>>(
                    std::bind(std::forward<F>(f), std::forward<Args>(args)...));
                std::lock_guard<std::mutex> lk(control_->mtx_);
                task_.swap(next);
                // 设置状态为 INIT，表示任务已设置但线程未启动
                if (control_->state_ == ThreadState::STOPPED) control_->state_.store(ThreadState::INIT);
            }

            /**
             * @brief 启动线程并执行绑定的任务。
             * 创建并启动内部的 std::thread 对象，该线程将执行 threadFunc 方法。
             * 只能在线程状态为 INIT 或 STOPPED 时调用。
             *
             * @param detached 保留旧参数以兼容调用。工作线程由对象管理，stop 会等待退出。
             */
            void start(bool detached = false);

            /**
             * @brief 请求停止线程并等待其退出 (join)。
             * 设置停止标志，通知线程退出其任务循环，然后等待线程完成执行并 join。
             * 请求停止时解除当时的绑定。工作线程自身调用时不等待自己退出。
             */
            void stop();

            /**
             * @brief 暂停线程执行任务。
             * 暂停尚未开始执行的任务。已开始执行的任务可继续运行至完成。
             */
            void pause();

            /**
             * @brief 恢复线程执行任务。
             * 清除暂停标志，并通知等待中的线程恢复执行。
             */
            void resume();

            /**
             * @brief 停止当前线程（如果正在运行）并重新启动。
             * 停止并等待旧线程，默认重用原任务。等待期间如有新的有效绑定，则启动新任务。
             *
             * @param detached 保留旧参数以兼容调用。新线程由对象管理。
             */
            void restart(bool detached = false);

            /**
             * @brief 获取当前线程状态。
             * 返回线程当前的运行状态。
             *
             * @return 线程状态枚举值。
             */
            ThreadState getState() const { return control_->state_.load(); }

            /**
             * @brief 查询是否已请求停止（stop/restart 请求后立即为 true）。
             * @details 周期性任务的循环应以本方法作为退出条件，而不是等待
             *          getState() == STOPPED。后者要等任务返回后才会写入，
             *          且不代表线程局部对象的析构已经结束。
             */
            bool isStopRequested() const { return control_->stopFlag_.load(); }

            // --- 扩展接口 ---

            /**
             * @brief 设置线程池实例 (用于未来扩展)。
             * 将一个 IThreadPool 实例的共享指针与此 ThreadWrapper 关联。
             * 当前 ThreadWrapper 的核心功能不直接使用此接口，用于未来集成到线程池管理框架。
             *
             * @param pool 线程池的共享指针。
             */
            void setThreadPool(std::shared_ptr<IThreadPool> pool)
            {
                std::lock_guard<std::mutex> lk(control_->mtx_);
                threadPool_.swap(pool); // 参数在锁外析构
            }

            /**
             * @brief 设置线程间通信实例 (用于未来扩展)。
             * 将一个 ICommunicator 实例的共享指针与此 ThreadWrapper 关联。
             * 当前 ThreadWrapper 的核心功能不直接使用此接口，用于未来集成线程间通信功能。
             *
             * @param comm 通信器的共享指针。
             */
            void setCommunicator(std::shared_ptr<ICommunicator> comm)
            {
                std::lock_guard<std::mutex> lk(control_->mtx_);
                communicator_.swap(comm);
            }

        private:
            /**
             * @brief 线程实际执行函数。
             * 这是 std::thread 启动后执行的函数。它负责调用绑定的任务 (`task_`)，
             * 并在任务执行过程中处理暂停/恢复和停止的逻辑（如果任务函数支持）。
             * 还会更新线程状态 (`state_`)。
             */
            struct Control;
            static void threadFunc(Control& control, const std::function<void()>& task);
            void startLocked();
            void stopLocked(std::shared_ptr<std::function<void()>>& retired);
            void requestStop(std::shared_ptr<std::function<void()>>* retired = nullptr);
            bool waitForStop(std::chrono::milliseconds delay);
            friend class Scheduler;
            inline static thread_local const Control* current_control_ = nullptr;
            std::mutex lifecycle_mutex_;

            /**
             * @brief 工作线程对象。
             * 封装了底层的 std::thread。
             */
            std::thread worker_;

            /**
             * @brief 要执行的任务。
             * 存储通过 setTask 绑定的可调用对象。
             */
            std::shared_ptr<std::function<void()>> task_;

            /**
             * @brief 互斥锁。
             * 用于保护 task_ 的访问以及与条件变量 cv_ 配合使用。
             */
            struct Control
            {
                std::mutex mtx_;
                std::condition_variable cv_;
                std::atomic<bool> stopFlag_{false};
                std::atomic<bool> pauseFlag_{false};
                std::atomic<ThreadState> state_{ThreadState::INIT};
                // 仅由 Scheduler 在线程启动前设置。取消时仍进入包装函数完成注销。
                bool schedulerDispatch_ = false;
            };
            std::shared_ptr<Control> control_ = std::make_shared<Control>();

            /**
             * @brief 线程池接口 (占位)。
             * 用于未来将 ThreadWrapper 集成到线程池中，当前不直接使用。
             */
            std::shared_ptr<IThreadPool> threadPool_;

            /**
             * @brief 通信接口 (占位)。
             * 用于未来在线程间进行消息通信，当前不直接使用。
             */
            std::shared_ptr<ICommunicator> communicator_;
        };
    } // namespace LSX_LIB::Thread
} // namespace LSX_LIB

#endif //THREADWRAPPER_H
