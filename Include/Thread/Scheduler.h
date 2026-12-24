/**
 * @file Scheduler.h
 * @brief 任务调度器
 * @details 定义了 LSX_LIB::Thread 命名空间下的 Scheduler 类，
 * 这是一个任务调度器，利用 ThreadWrapper 类来管理一次性延迟任务和周期性任务。
 * 它允许用户提交一个函数，指定延迟时间或周期间隔，然后在独立的线程中执行这些任务。
 * Scheduler 负责创建和管理这些任务线程的生命周期，并在析构或调用 shutdown 时停止所有正在运行的任务。
 * 使用互斥锁确保在多线程环境下安全地管理任务列表。
 * @author 连思鑫（liansixin）
 * @date 2025-5-7
 * @version 1.0
 *
 * ### 核心功能
 * - **一次性任务调度**: 支持延迟指定时间后执行一次任务。
 * - **周期性任务调度**: 支持每隔指定时间周期性地执行任务。
 * - **任务线程管理**: 为每个任务创建并管理独立的线程。
 * - **优雅关闭**: 在析构或调用 shutdown 时，会尝试停止所有由调度器管理的任务线程。
 * - **线程安全**: 使用互斥锁保护内部的任务列表，支持在多线程环境中提交和停止任务。
 *
 * ### 使用示例
 *
 * @code
 * #include "Scheduler.h"
 * #include <iostream>
 * #include <chrono>
 * #include <thread>
 *
 * // 示例任务函数
 * void my_once_task() {
 * std::cout << "一次性任务在线程 " << std::this_thread::get_id() << " 中执行。" << std::endl;
 * }
 *
 * void my_periodic_task() {
 * std::cout << "周期性任务在线程 " << std::this_thread::get_id() << " 中执行。" << std::endl;
 * }
 *
 * int main() {
 * LSX_LIB::Thread::Scheduler scheduler;
 *
 * std::cout << "调度一个一次性任务，延迟 2 秒执行..." << std::endl;
 * scheduler.scheduleOnce(2000, my_once_task);
 *
 * std::cout << "调度一个周期性任务，每隔 1 秒执行..." << std::endl;
 * scheduler.schedulePeriodic(1000, my_periodic_task);
 *
 * std::cout << "主线程等待 5 秒..." << std::endl;
 * std::this_thread::sleep_for(std::chrono::seconds(5));
 *
 * std::cout << "主线程调用 shutdown 停止所有任务..." << std::endl;
 * scheduler.shutdown();
 *
 * std::cout << "主线程退出。" << std::endl;
 * return 0;
 * }
 * @endcode
 *
 * ### 注意事项
 * - **线程创建**: 每个调度的任务都会创建一个新的 ThreadWrapper 对象，并在其内部启动一个新线程。如果调度大量任务，可能会消耗较多系统资源。
 * - **任务生命周期**: 任务线程的生命周期由 Scheduler 管理，结束后自动回收。一旦 Scheduler 对象被销毁或调用 shutdown，所有关联的任务线程将被请求停止。
 * - **任务停止**: 回调内调用 `shutdown()` 只请求整组停止，外部调用会等仍在执行的回调退出。已经进入用户代码的回调不会被强制中断。
 * - **异常处理**: 调度器记录回调抛出的异常；周期任务仍可在下一周期执行。
 * - **所有权**: Scheduler 不可拷贝或移动。
 */

//
// Created by admin on 2025/5/7.
//

#ifndef SCHEDULER_H
#define SCHEDULER_H
#pragma once
// 包含全局错误锁头文件
#include "DataTransfer/GlobalErrorMutex.h"
// 包含 LIBLSX::LockManager::LockGuard 头文件
#include "LockManager/LockGuard.h"

#include "ThreadWrapper.h" // 包含 ThreadWrapper 类定义
#include <condition_variable>
#include <cstdint>
#include <vector> // 包含 std::vector
#include <memory> // 包含 std::shared_ptr
#include <functional> // 包含 std::function
#include <mutex> // 添加 mutex，包含 std::mutex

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
         * @brief 任务调度器。
         * 基于 ThreadWrapper 实现，用于调度一次性延迟任务和周期性任务。
         * 管理任务线程的创建、执行和停止。
         */
        class Scheduler
        {
        public:
            /**
             * @brief 默认构造函数。
             * 初始化 Scheduler 对象。
             */
            Scheduler() = default;

            /**
             * @brief 析构函数。
             * 在 Scheduler 对象销毁时自动调用 shutdown()，停止所有管理的任务线程。
             */
            ~Scheduler() { shutdown(); } // 析构时停止所有任务

            // 禁止拷贝和赋值，防止多个 Scheduler 对象管理同一组任务线程，导致双重释放等问题
            /**
             * @brief 禁用拷贝构造函数。
             */
            Scheduler(const Scheduler&) = delete;
            /**
             * @brief 禁用赋值运算符。
             */
            Scheduler& operator=(const Scheduler&) = delete;

            /**
             * @brief 禁用移动构造函数。
             */
            Scheduler(Scheduler&&) = delete;
            /**
             * @brief 禁用移动赋值运算符。
             */
            Scheduler& operator=(Scheduler&&) = delete;

            using TaskId = std::uint64_t;
            static constexpr TaskId kInvalidTaskId = 0;

            /**
             * @brief 延迟指定时间后执行一次任务。
             * 创建一个 ThreadWrapper 对象，用于在指定延迟后执行一次给定的可调用对象。
             * 任务线程的生命周期由 Scheduler 管理。
             *
             * @param delayMs 延迟执行的毫秒数。
             * @param func 要执行的可调用对象，其签名必须是 `void()`。
             */
            void scheduleOnce(int delayMs, std::function<void()> func);

            /// 延迟执行一次任务，并返回可用于 cancel() 的任务句柄。
            TaskId scheduleOnceWithId(int delayMs, std::function<void()> func);

            /**
             * @brief 每隔指定时间周期性执行任务。
             * 创建一个 ThreadWrapper 对象，用于每隔指定间隔周期性地执行给定的可调用对象。
             * 任务线程的生命周期由 Scheduler 管理。
             *
             * @param intervalMs 周期性执行的时间间隔，单位为毫秒。非正数时不提交任务。
             * @param func 要执行的可调用对象，其签名必须是 `void()`。
             */
            void schedulePeriodic(int intervalMs, std::function<void()> func);

            /// 周期执行任务，并返回可用于 cancel() 的任务句柄。
            TaskId schedulePeriodicWithId(int intervalMs, std::function<void()> func);

            /// 取消指定任务；返回 true 表示找到并已请求停止。不会阻塞等待已在执行的回调。
            bool cancel(TaskId id);

            /**
             * @brief 停止所有由调度器创建和管理的任务线程。
             * 向所有活跃的任务线程发送停止请求，并等待它们完成执行后加入。
             * 回调内调用只请求整组停止；尚在延迟等待的任务会自动取消并异步释放捕获。
             * 外部调用等待已开始的回调退出。
             * 外部等待期间拒绝新任务，等待完成后可重新调度。
             */
            void shutdown();

        private:
            struct Entry
            {
                TaskId id = kInvalidTaskId;
                std::shared_ptr<ThreadWrapper> worker;
                std::mutex start_mutex;
                bool cancelled = false;
            };
            struct Tasks
            {
                std::mutex mutex;
                std::condition_variable cv_done;
                std::vector<std::shared_ptr<Entry>> active;
                // 在所有外部等待者都能识别这一批任务的情况下，串行执行 join。
                std::vector<std::shared_ptr<Entry>> stopping;
                std::size_t live_workers = 0;
                bool shutting_down = false;
                std::mutex join_mutex;
            };
            TaskId schedule(int delayMs, int intervalMs, std::function<void()> func);
            std::shared_ptr<Tasks> tasks_ = std::make_shared<Tasks>();
        };
    } // namespace Thread
} // namespace LSX_LIB

#endif //SCHEDULER_H
