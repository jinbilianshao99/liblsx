/************************************************************
 * @file ThreadPool.h
 * @brief 实现一个线程池，用于管理多个工作线程并执行任务队列中的任务。
 * 该类继承自 IThreadPool 接口。
 *
 * 创建于 2024-03-07 更新于2024/10/28
 * 作者：连思鑫
 *
 * @interface
 * - ThreadPool(size_t numThreads = std::thread::hardware_concurrency()) : stop(false): 构造函数，创建指定数量的工作线程
 * - void enqueue(std::function<void()> task) override: 实现 IThreadPool 接口，将无返回值无参数的任务添加到任务队列中
 * - template<class F, class... Args>
 * auto enqueue(F&& f, Args&&... args) -> std::future<std::invoke_result_t<StoredArg<F>, StoredArg<Args>...>>: 将任意可调用对象作为任务添加到任务队列中，并返回对应的 std::future 对象
 * - void shutdown() override: 实现 IThreadPool 接口，关闭线程池，并等待所有工作线程退出
 * - ~ThreadPool(): 析构函数，调用 shutdown() 方法
 *
 * @example
 * @code
 * #include <algorithm>
#include <iostream>
 * #include <unistd.h>
 * #include <ThreadPool.h>
 * #include <IThreadPool.h> // 包含接口头文件
 * #include <future>
 *
 * // 示例任务函数 (无返回值无参数，符合 IThreadPool::enqueue 签名)
 * void simpleTask() {
 * pthread_t tid = pthread_self();
 * std::cout << "Simple Task started with ID: " << tid << std::endl;
 * std::cout << "Simple Task " << tid << ": Running" << std::endl;
 * // 模拟工作
 * std::this_thread::sleep_for(std::chrono::milliseconds(100));
 * std::cout << "Simple Task " << tid << ": Finished" << std::endl;
 * }
 *
 * // 示例任务函数 (带参数和返回值)
 * int complexTask(int x, int y) {
 * pthread_t tid = pthread_self();
 * std::cout << "Complex Task started with ID: " << tid << std::endl;
 * std::cout << "Complex Task " << tid << ": Running with " << x << ", " << y << std::endl;
 * // 模拟工作
 * std::this_thread::sleep_for(std::chrono::milliseconds(200));
 * int result = x + y;
 * std::cout << "Complex Task " << tid << ": Finished with result " << result << std::endl;
 * return result;
 * }
 *
 * int main() {
 * // 使用具体实现类
 * LSX_LIB::Thread::ThreadPool pool(2); // 创建一个包含 2 个线程的线程池
 *
 * // 通过 IThreadPool 接口提交任务 (无返回值无参数)
 * LSX_LIB::Thread::IThreadPool* i_pool = &pool;
 * i_pool->enqueue(simpleTask);
 * i_pool->enqueue(simpleTask);
 *
 * // 通过 ThreadPool 具体类提交任务 (带返回值和参数)
 * auto future1 = pool.enqueue(complexTask, 10, 20);
 * auto future2 = pool.enqueue([](const std::string& msg){
 * std::cout << "Lambda Task: " << msg << std::endl;
 * return msg.length();
 * }, "Hello Lambda!");
 *
 * // 获取 future 结果
 * std::cout << "Result of complexTask: " << future1.get() << std::endl;
 * std::cout << "Result of Lambda Task: " << future2.get() << std::endl;
 *
 * // 线程池在 main 函数结束时自动调用析构函数，进而调用 shutdown
 * // 或者可以显式调用 shutdown
 * // pool.shutdown();
 *
 * std::cout << "主线程退出。" << std::endl;
 * return 0;
 * }
 * @endcode
 ************************************************************/

#ifndef KKTRAFFIC_THREADPOOL_H
#define KKTRAFFIC_THREADPOOL_H
#pragma once
// 包含全局错误锁头文件
#include "DataTransfer/GlobalErrorMutex.h"
// 包含 LIBLSX::LockManager::LockGuard 头文件
#include "LockManager/LockGuard.h"
#include <algorithm>
#include <iostream>
#include <stdexcept>
#include <queue>
#include <thread>
#include <mutex>
#include <condition_variable>
#include <functional>
#include <vector>
#include <future>
#include <memory>
#include <tuple>
#include <utility> // For std::forward, std::move
#include <type_traits> // For std::invoke_result_t (C++17)

// 包含 IThreadPool 接口定义
#include "IThreadPool.h"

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
         * @brief 线程池类，管理多个工作线程并执行任务队列中的任务。
         * 该类继承自 IThreadPool 接口，提供了标准的线程池接口，
         * 并额外支持提交带返回值和参数的任务。
         */
        class ThreadPool : public Thread::IThreadPool // 继承 IThreadPool 接口
        {
            // 正常实参按值保存：左值传副本，右值在唯一一次调用时移动；
            // 需要引用原对象时由调用者显式传入 std::ref / std::cref。
            template<class T>
            using StoredArg = std::conditional_t<std::is_lvalue_reference_v<T>,
                                                 std::decay_t<T>&, std::decay_t<T>&&>;
        public:
            /**
             * @brief 构造函数，创建指定数量的工作线程。
             *
             * 初始化线程池，创建指定数量的工作线程并使其进入等待状态，准备执行任务。
             *
             * @param numThreads 线程池中工作线程的数量，默认为硬件并发线程数。
             */
            ThreadPool(size_t numThreads = std::thread::hardware_concurrency())
            {
                // 确保线程数量至少为 1
                if (numThreads == 0) numThreads = 1;

                workers.reserve(numThreads);
                worker_ids_.reserve(numThreads);
                try
                {
                    for (size_t i = 0; i < numThreads; ++i)
                    {
                        std::lock_guard<std::mutex> lock(ids_mutex_);
                        workers.emplace_back([this] {
                            runWorker();
                            // Remove the ID before the OS can reuse it for another thread.
                            std::lock_guard<std::mutex> guard(ids_mutex_);
                            const auto id = std::this_thread::get_id();
                            worker_ids_.erase(std::remove(worker_ids_.begin(), worker_ids_.end(), id),
                                              worker_ids_.end());
                        });
                        worker_ids_.push_back(workers.back().get_id());
                    }
                }
                catch (...)
                {
                    // 创建中途失败时，先回收已启动的线程再传播异常。
                    shutdown();
                    throw;
                }
            }

            /**
             * @brief 实现 IThreadPool 接口，向任务队列添加一个无返回值无参数的任务。
             *
             * 将一个 `std::function<void()>` 类型的任务添加到任务队列中。
             *
             * @param task 要执行的无返回值无参数任务。
             */
            void enqueue(std::function<void()> task) override // 实现 IThreadPool::enqueue
            {
                if (!task)
                {
                    std::cerr << "[LIBLSX] ThreadPool: ignored empty task.\n";
                    return;
                }
                {
                    // 锁定任务队列，添加任务
                    std::lock_guard<std::mutex> lock(queue_mutex);

                    // 检查线程池是否已停止
                    if (stop)
                    {
                        // 根据需求，可以抛出异常或记录错误
                        std::cerr << "ThreadPool is stopped, cannot enqueue task." << std::endl;
                        return; // 或者 throw std::runtime_error("enqueue on stopped ThreadPool");
                    }

                    // 将任务添加到队列
                    tasks.emplace(std::move(task));
                }
                // 通知一个等待中的工作线程有新任务
                condition.notify_one();
            }


            /**
             * @brief 向任务队列添加任意可调用对象作为任务，并返回对应的 future 对象。
             *
             * 将一个可调用对象（函数、lambda、函数对象等）及其参数包装成一个任务，
             * 添加到任务队列中，并返回一个 `std::future` 对象，用于获取任务的执行结果。
             *
             * @tparam F 任务函数类型。
             * @tparam Args 任务函数参数类型。
             * @param f 要执行的任务函数。
             * @param args 任务函数的参数。
             * @return std::future<std::invoke_result_t<StoredArg<F>, StoredArg<Args>...>> 返回任务的 future 对象，用于获取任务执行结果。
             */
            template <class F, class... Args>
            auto enqueue(F&& f, Args&&... args) -> std::future<std::invoke_result_t<StoredArg<F>, StoredArg<Args>...>>
            {
                // 推导任务的返回类型（库要求 C++17，统一走 invoke_result_t）
                using return_type = std::invoke_result_t<StoredArg<F>, StoredArg<Args>...>;
                auto task = makeTask(std::forward<F>(f), std::forward<Args>(args)...);

                // 获取与 packaged_task 关联的 future
                std::future<return_type> res = task->get_future();
                {
                    // 锁定任务队列，添加包装后的任务
                    std::lock_guard<std::mutex> lock(queue_mutex);

                    // 检查线程池是否已停止
                    if (stop)
                    {
                        std::cerr << "ThreadPool is stopped, cannot enqueue task." << std::endl;
                        // 根据需求，可以抛出异常
                        // throw std::runtime_error("enqueue on stopped ThreadPool");
                        // 返回一个无效的 future
                        return std::future<return_type>();
                    }

                    // 将 packaged_task 的执行包装成 std::function<void()> 并添加到任务队列
                    tasks.emplace([task = std::move(task)]() { (*task)(); });
                }
                // 通知一个等待中的工作线程有新任务
                condition.notify_one();
                // 返回 future 对象
                return res;
            }

            /// 与 enqueue(f, args...) 等价的语义化别名；停止后抛出 std::runtime_error。
            template <class F, class... Args>
            auto submit(F&& f, Args&&... args) -> std::future<std::invoke_result_t<StoredArg<F>, StoredArg<Args>...>>
            {
                using return_type = std::invoke_result_t<StoredArg<F>, StoredArg<Args>...>;
                auto task = makeTask(std::forward<F>(f), std::forward<Args>(args)...);

                std::future<return_type> res = task->get_future();
                {
                    std::lock_guard<std::mutex> lock(queue_mutex);
                    if (stop)
                        throw std::runtime_error("submit on stopped ThreadPool");
                    tasks.emplace([task = std::move(task)]() { (*task)(); });
                }
                condition.notify_one();
                return res;
            }

            /// 当前排队等待执行的任务数量。
            std::size_t pendingTasks() const
            {
                std::lock_guard<std::mutex> lock(queue_mutex);
                return tasks.size();
            }

            /// 阻塞直到所有已提交任务执行完毕（队列为空且无活跃任务）。不可从工作线程内调用。
            void waitIdle()
            {
                if (onWorkerThread())
                    throw std::logic_error("waitIdle called from ThreadPool worker thread");
                std::unique_lock<std::mutex> lock(queue_mutex);
                idle_condition_.wait(lock, [this] { return tasks.empty() && active_tasks_ == 0; });
            }

            /// 停止接受新任务，已提交的任务继续执行。可从任意线程调用，不等待任务完成。
            void requestStop()
            {
                {
                    std::lock_guard<std::mutex> lock(queue_mutex);
                    if (stop)
                        return;
                    stop = true;
                }
                condition.notify_all();
            }

            /// 外部调用者等待队列排空和工作线程退出。池内调用只发出停止请求。
            void shutdown() override
            {
                requestStop();
                if (onWorkerThread())
                    return;

                std::lock_guard<std::mutex> lock(join_mutex);
                for (std::thread& worker : workers)
                    if (worker.joinable())
                        worker.join();
            }

            /**
             * @brief 析构函数，关闭线程池。
             *
             * 在线程池外销毁对象。析构会等待工作线程退出。
             */
            ~ThreadPool()
            {
                shutdown(); // 调用 shutdown 方法
            }

        private:
            template<class F, class... Args>
            static auto makeTask(F&& f, Args&&... args)
            {
                using return_type = std::invoke_result_t<StoredArg<F>, StoredArg<Args>...>;
                using Task = std::packaged_task<return_type()>;
                auto invoke = [fn = std::forward<F>(f),
                               params = std::tuple<std::decay_t<Args>...>(std::forward<Args>(args)...)]
                    () mutable -> return_type {
                        return std::apply([&](auto&... values) -> return_type {
                            return std::invoke(static_cast<StoredArg<F>>(fn),
                                               static_cast<StoredArg<Args>>(values)...);
                        }, params);
                    };
#ifdef _MSC_VER
                // Older MSVC packaged_task implementations require a copyable target.
                if constexpr (!std::is_copy_constructible_v<decltype(invoke)>)
                {
                    auto owned = std::make_shared<decltype(invoke)>(std::move(invoke));
                    return std::make_shared<Task>([owned]() -> return_type { return (*owned)(); });
                }
                else
#endif
                    return std::make_shared<Task>(std::move(invoke));
            }

            bool onWorkerThread() const
            {
                std::lock_guard<std::mutex> lock(ids_mutex_);
                const auto self = std::this_thread::get_id();
                return std::find(worker_ids_.begin(), worker_ids_.end(), self) != worker_ids_.end();
            }

            void runWorker()
            {
                while (true)
                {
                    std::function<void()> task;
                    {
                        std::unique_lock<std::mutex> lock(queue_mutex);
                        condition.wait(lock, [this] { return stop || !tasks.empty(); });
                        if (stop && tasks.empty())
                            return;
                        task = std::move(tasks.front());
                        tasks.pop();
                        ++active_tasks_;
                    }
                    // packaged_task 将异常交给 future；纯 void 接口没有 future，
                    // 故在工作线程边界处理，不能让单个任务终止整个进程。
                    try
                    {
                        task();
                    }
                    catch (const std::exception& error)
                    {
                        std::cerr << "[LIBLSX] ThreadPool task failed: " << error.what() << '\n';
                    }
                    catch (...)
                    {
                        std::cerr << "[LIBLSX] ThreadPool task failed.\n";
                    }
                    {
                        std::lock_guard<std::mutex> lock(queue_mutex);
                        --active_tasks_;
                        if (tasks.empty() && active_tasks_ == 0)
                            idle_condition_.notify_all();
                    }
                }
            }

            std::vector<std::thread> workers; /**< 工作线程数组。存储线程池中的工作线程对象。 */
            std::vector<std::thread::id> worker_ids_; /**< 由 ids_mutex_ 保护的线程 ID（避免与 join 或构造竞态）。 */
            mutable std::mutex ids_mutex_;
            std::queue<std::function<void()>> tasks; /**< 任务队列。存储待执行的任务，每个任务是一个 `std::function<void()>`。 */
            mutable std::mutex queue_mutex; /**< 互斥锁，保护任务队列的并发访问。 */
            std::mutex join_mutex; /**< 串行化外部调用者对工作线程的 join。 */
            std::condition_variable condition; /**< 条件变量，用于工作线程在任务队列为空时等待，以及在有新任务或线程池停止时被唤醒。 */
            std::condition_variable idle_condition_;
            std::size_t active_tasks_ = 0;
            bool stop = false; /**< 由 queue_mutex 保护的停止标志。 */
        };
    }
} // namespace LSX_LIB

#endif // KKTRAFFIC_THREADPOOL_H
