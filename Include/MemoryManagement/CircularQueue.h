/**
 * @file CircularQueue.h
 * @brief 循环队列类 (模板)
 * @details 定义了 LSX_LIB::Memory 命名空间下的 CircularQueue 类，
 * 这是一个模板类，用于实现一个线程安全的、固定可用容量的循环队列。
 * 队列基于一个内部的 std::vector，利用头部和尾部索引实现循环存储。
 * 提供非阻塞的数据放入（Enqueue/Put）和取出（Dequeue/Get）操作，
 * 并使用 std::mutex 来保证在多线程环境下的线程安全访问。
 * 类禁用了拷贝和赋值，以避免线程同步状态的复杂性。
 * @author 连思鑫（liansixin）
 * @date 2025-5-7
 * @version 1.0
 *
 * ### 核心功能
 * - **模板类**: 入队时复制元素，队列仅在槽位占用时保有对象。
 * - **固定可用容量**: 在构造时指定队列的最大可用元素数量。
 * - **循环队列**: 利用底层线性缓冲区模拟循环队列的行为，高效利用内存。
 * - **非阻塞操作**: 提供 `Enqueue`/`Put` 和 `Dequeue`/`Get` 方法，在队列满或空时立即返回。
 * - **线程安全**: 使用内部互斥锁 (`std::mutex`) 保护对队列状态和底层缓冲区的并发访问。
 * - **状态查询**: 提供 `IsEmpty`, `IsFull`, `Size`, `Capacity` 方法查询队列状态和属性。
 * - **Peek 操作**: 支持查看队列头部的元素而不将其移除。
 * - **资源管理**: RAII 模式，`std::vector` 自动管理底层内存。
 *
 * ### 使用示例
 *
 * @code
 * #include "CircularQueue.h"
 * #include <iostream>
 * #include <vector>
 * #include <thread>
 * #include <string>
 * #include <chrono>
 *
 * // 创建一个可用容量为 5 的整数循环队列
 * LSX_LIB::Memory::CircularQueue<int> int_queue(5);
 *
 * // 生产者线程
 * void int_producer(int id) {
 * for (int i = 0; i < 10; ++i) {
 * int value = i + id * 100;
 * std::cout << "[Int Producer " << id << "] Attempting to put value " << value << "..." << std::endl;
 * // 非阻塞 Put，如果队列满则失败
 * if (int_queue.Put(value)) {
 * std::cout << "[Int Producer " << id << "] Successfully put value " << value << ". Queue size: " << int_queue.Size() << std::endl;
 * } else {
 * std::cerr << "[Int Producer " << id << "] Failed to put value " << value << " (queue full)." << std::endl;
 * }
 * std::this_thread::sleep_for(std::chrono::milliseconds(50)); // 短暂休息
 * }
 * }
 *
 * // 消费者线程
 * void int_consumer(int id) {
 * for (int i = 0; i < 10; ++i) {
 * std::cout << "[Int Consumer " << id << "] Attempting to get value " << i << "..." << std::endl;
 * // 非阻塞 Get，如果队列空则返回 nullopt
 * std::optional<int> value = int_queue.Get();
 * if (value) {
 * std::cout << "[Int Consumer " << id << "] Successfully got value " << *value << ". Queue size: " << int_queue.Size() << std::endl;
 * } else {
 * std::cerr << "[Int Consumer " << id << "] Failed to get value " << i << " (queue empty)." << std::endl;
 * }
 * std::this_thread::sleep_for(std::chrono::milliseconds(150)); // 模拟处理时间
 * }
 * }
 *
 * int main() {
 * std::cout << "Int Queue created with usable capacity " << int_queue.Capacity() << std::endl;
 *
 * std::thread p1(int_producer, 1);
 * std::thread c1(int_consumer, 1);
 * std::thread p2(int_producer, 2);
 * std::thread c2(int_consumer, 2);
 *
 * p1.join();
 * c1.join();
 * p2.join();
 * c2.join();
 *
 * std::cout << "All threads finished." << std::endl;
 * std::cout << "Final queue size: " << int_queue.Size() << std::endl;
 *
 * // 示例：使用 Peek（v0.6.1 起返回 std::optional）
 * if (!int_queue.IsEmpty()) {
 * auto peeked_value = int_queue.Peek();
 * if (peeked_value) std::cout << "Peeked at front value: " << *peeked_value << std::endl;
 * }
 *
 * // 示例：清空队列
 * int_queue.Clear();
 * std::cout << "Queue cleared. IsEmpty: " << int_queue.IsEmpty() << std::endl;
 *
 * std::cout << "主线程退出。" << std::endl;
 * return 0;
 * }
 * @endcode
 *
 * ### 注意事项
 * - **固定可用容量**: 队列创建后，其可用容量是固定的。底层 vector 的实际大小是可用容量加一，用于区分满和空的状态。
 * - **非阻塞**: `Enqueue`/`Put` 和 `Dequeue`/`Get` 方法是非阻塞的。在队列满或空时会立即返回，而不是等待。如果需要阻塞行为，可以考虑在此基础上使用条件变量或使用专门的阻塞队列实现。
 * - **线程安全**: 所有公共方法都通过互斥锁保护，支持多线程访问。
 * - **数据复制/移动**: `Enqueue`/`Put` 复制元素。`Dequeue`/`Get` 返回元素的拷贝或移动后的值。`Peek` 返回 std::optional<T>。
 * - **异常处理**: 容量为 0 抛出 std::invalid_argument。满时入队返回 false，空时取出/查看返回 std::nullopt。
 *   内存分配和元素构造异常向上传递；支持复制时，返回值构造失败不会移除队首。元素构造期间不得重入同一队列。
 * - **拷贝/移动**: 队列自身含有互斥锁，不能拷贝或移动。
 * - **底层实现细节**: 底层 vector 的大小比可用容量大 1 是循环队列的标准实现技巧，用于区分队列满和空的状态。
 */

#ifndef LSX_LIB_MEMORY_CIRCULAR_QUEUE_H
#define LSX_LIB_MEMORY_CIRCULAR_QUEUE_H
#pragma once
// 包含全局错误锁头文件
#include "DataTransfer/GlobalErrorMutex.h"
// 包含 LSX_LIB::LockManager::LockGuard 头文件
#include "LockManager/LockGuard.h"
#include <vector> // For std::vector
#include <optional>
#include <limits>
#include <exception>
#include <memory>
#include <type_traits>
#include <stdexcept> // For exceptions (std::invalid_argument, std::out_of_range)
#include <algorithm> // For std::min (not directly used in provided code, but common)
#include <mutex>    // For thread safety (std::mutex, std::lock_guard)
#include <condition_variable> // For potential blocking operations (std::condition_variable) - commented out in provided code
#include <utility> // For std::move
// #include <iostream> // For example output - prefer logging


/**
 * @brief LSX 库的根命名空间。
 */
namespace LSX_LIB {
    /**
     * @brief 内存管理相关的命名空间。
     * 包含内存缓冲区和相关工具。
     */
    namespace Memory {

        /**
         * @brief 循环队列类 (模板)。
         * 实现一个线程安全的、固定可用容量的循环队列，入队时复制元素，队列仅在槽位占用时保有对象。
         * 提供非阻塞的放入和取出操作。
         * @tparam T 队列中存储的元素类型。
         */
        // 3. CircularQueue Module (循环队列模块)
        // 实现循环利用存储空间的队列 (模板类)
        // 接口优化：增加Clear, Peek, Put/Get别名
        // 线程安全：使用 std::mutex
        template<typename T>
        class CircularQueue {
        private:
            /**
             * @brief 存储队列数据的底层 vector。
             * 实际大小为 capacity_，等于可用容量加一。
             */
            // 普通数值仍使用预分配的槽位。带析构的对象用独立节点，
            // 以便在锁内只移交所有权、锁外析构（即使 T 只能复制）。
            static constexpr bool inline_slot = std::is_trivially_destructible_v<T> &&
                                                std::is_copy_constructible_v<T>;
            using Slot = std::conditional_t<inline_slot, std::optional<T>, std::unique_ptr<T>>;
            std::vector<Slot> data_vector_;
            /**
             * @brief 底层 vector 的实际大小。
             * 等于可用容量加一，用于区分队列满和空的状态。
             */
            size_t capacity_; // Actual allocated size (usable capacity + 1)
            /**
             * @brief 队列头部索引。
             * 指向队列中最旧的有效元素的索引。
             */
            size_t head_ = 0; // Index of the front element
            /**
             * @brief 队列尾部索引。
             * 指向下一个新元素将要插入的位置的索引。
             */
            size_t tail_ = 0; // Index where the next element will be inserted
            /**
             * @brief 队列中当前存储的元素数量。
             */
            size_t current_size_ = 0;
            /**
             * @brief 互斥锁。
             * 用于保护队列的状态变量 (head_, tail_, current_size_) 和底层缓冲区 (data_vector_) 的并发访问。
             */
            // ---- 不加锁内部检查：仅供已持有 mutex_ 的成员函数调用 ----
            bool IsEmptyUnlocked() const { return current_size_ == 0; }
            bool IsFullUnlocked() const { return (tail_ + 1) % capacity_ == head_; }

            mutable std::mutex mutex_; // Thread safety mutex
            // std::condition_variable cv_read_; // For potential blocking operations (commented out in provided code)
            // std::condition_variable cv_write_; // For potential blocking operations (commented out in provided code)


        public:
            /**
             * @brief 构造函数。
             * 初始化循环队列，分配底层 vector 缓冲区。
             *
             * @param usable_capacity 队列的最大可用元素数量。必须大于 0。
             * @throws std::invalid_argument 如果 usable_capacity 为 0。
             * @throws std::bad_alloc 如果底层 vector 内存分配失败。
             */
            // Constructor with fixed capacity
            // Note: The constructor argument is the usable capacity.
            CircularQueue(size_t usable_capacity) : capacity_(0) {
                if (usable_capacity == (std::numeric_limits<size_t>::max)())
                    throw std::length_error("CircularQueue capacity overflow");
                capacity_ = usable_capacity + 1; // Use capacity+1 to distinguish full/empty
                if (usable_capacity == 0) {
                    throw std::invalid_argument("CircularQueue usable capacity must be greater than 0");
                }
                // Lock during construction if shared state could be accessed before constructor finishes
                // No need for lock here as no other threads can access the object during construction
                data_vector_.resize(capacity_);
                // std::cout << "CircularQueue: Created with usable capacity " << usable_capacity << std::endl; // Use logging
            }

            /**
             * @brief 析构函数。
             * 默认析构函数，由 std::vector 自动管理底层内存释放。
             */
            ~CircularQueue() = default;

            // Prevent copying and assignment
            /**
             * @brief 禁用拷贝构造函数。
             * 循环队列包含同步原语和状态，拷贝不安全。
             */
            CircularQueue(const CircularQueue&) = delete;
            /**
             * @brief 禁用拷贝赋值运算符。
             * 循环队列包含同步原语和状态，拷贝不安全。
             */
            CircularQueue& operator=(const CircularQueue&) = delete;
            // Consider adding move constructor/assignment if state transfer is safe

            // --- Management Functions ---
            /**
             * @brief 清空队列。
             * 在锁内移除所有元素，锁外释放资源；不保证擦除底层字节。
             * 若临时指针数组分配失败，队列不变。
             */
            void Clear() {
                std::vector<std::unique_ptr<T>> retired;
                std::lock_guard<std::mutex> lock(mutex_);
                if constexpr (!inline_slot) retired.reserve(current_size_);
                while (current_size_ != 0) {
                    auto& slot = data_vector_[head_];
                    if constexpr (inline_slot) slot.reset();
                    else retired.push_back(std::move(slot));
                    head_ = (head_ + 1) % capacity_;
                    --current_size_;
                }
            }

            // --- Data Access Functions (Non-blocking) ---
            /**
             * @brief 将一个元素添加到队列尾部 (非阻塞)。
             * 将指定元素复制到队列尾部的下一个可用位置。
             * 如果队列已满，立即返回 false。
             *
             * @param value 要放入的元素。
             * @return 如果成功放入元素，返回 true；如果队列已满，返回 false。
             */
            // Add an element to the back (Enqueue / Put)
            // Returns true on success, false if full
            bool Enqueue(const T& value) {
                std::unique_ptr<T> candidate;
                std::lock_guard<std::mutex> lock(mutex_);
                if (IsFullUnlocked()) return false;
                if constexpr (inline_slot) {
                    data_vector_[tail_].emplace(value);
                } else {
                    if constexpr (std::is_copy_constructible_v<T>) {
                        candidate = std::make_unique<T>(value);
                    } else {
                        // 兼容原先可默认构造、可复制赋值但没有复制构造的元素。
                        candidate = std::make_unique<T>();
                        *candidate = value;
                    }
                    data_vector_[tail_] = std::move(candidate);
                }
                tail_ = (tail_ + 1) % capacity_;
                current_size_++;
                // std::cout << "CircularQueue: Enqueued value." << std::endl; // Use logging
                // cv_read_.notify_one(); // Notify potential waiting readers (if blocking was enabled)
                return true;
            }

            /**
             * @brief 将一个元素添加到队列尾部 (非阻塞)。
             * 便利方法，别名 Enqueue。
             *
             * @param value 要放入的元素。
             * @return 如果成功放入元素，返回 true；如果队列已满，返回 false。
             */
            // Alias for Enqueue
            bool Put(const T& value) { return Enqueue(value); }


            /**
             * @brief 从队列头部移除并返回元素 (非阻塞)。
             * 将队列头部的元素移动或复制出来，并从队列中移除该元素。
             * 如果队列为空，立即返回 std::nullopt。
             *
             * @return 一个包含取出元素的 std::optional<T>。如果队列为空，返回 std::nullopt。
             */
            // Remove and return the element from the front (Dequeue / Get)
            std::optional<T> Dequeue() {
                std::unique_ptr<T> retired; // 在 lock 析构之后才释放原节点。
                std::lock_guard<std::mutex> lock(mutex_);
                if (IsEmptyUnlocked()) return std::nullopt;

                // C++17 直接构造返回对象。仅在构造成功后提交，防止复制抛错丢队首。
                struct CommitOnSuccess {
                    CircularQueue& queue;
                    std::unique_ptr<T>& old;
                    int exceptions = std::uncaught_exceptions();
                    ~CommitOnSuccess() {
                        if (std::uncaught_exceptions() != exceptions) return;
                        auto& slot = queue.data_vector_[queue.head_];
                        if constexpr (inline_slot) slot.reset();
                        else old = std::move(slot);
                        queue.head_ = (queue.head_ + 1) % queue.capacity_;
                        --queue.current_size_;
                    }
                } commit{*this, retired};
                return std::optional<T>(std::in_place, std::move_if_noexcept(*data_vector_[head_]));
            }

            /**
             * @brief 从队列头部移除并返回元素 (非阻塞)。
             * 便利方法，别名 Dequeue。
             *
             * @return 一个包含取出元素的 std::optional<T>。如果队列为空，返回 std::nullopt。
             */
            // Alias for Dequeue
            std::optional<T> Get() { return Dequeue(); }


            /**
             * @brief 查看队列头部的元素，但不移除 (非阻塞)。
             * @return 队首元素的副本；空队列返回 std::nullopt。
             */
            // Get the element at the front without removing it (Peek)
            // v0.6.1：返回类型从 const T& 改为 std::optional<T>——
            // 旧实现空队列抛 std::out_of_range，与 Dequeue 的 optional 语义不一致，
            // 且异常路径在无异常环境（嵌入式）不可用。破坏性变更已记录在 README。
            std::optional<T> Peek() const {
                std::lock_guard<std::mutex> lock(mutex_); // Thread safe peek
                if (IsEmptyUnlocked()) {   // 已持锁，走不加锁检查（IsEmpty 会重入死锁）
                    return std::nullopt;
                }
                // Peek 是"查看不移除"：必须拷贝而非 move。
                // 旧实现用 std::move 会掏空队首元素（std::string/vector 内容被搬走），
                // 而 head_/current_size_ 不变，队首变成被破坏的对象留在队列里。
                return std::optional<T>(std::in_place, std::as_const(*data_vector_[head_]));
            }


            // --- Status Functions ---
            /**
             * @brief 检查队列是否为空。
             *
             * @return 如果队列中当前没有元素，返回 true；否则返回 false。
             */
            // Check if the queue is empty
            bool IsEmpty() const {
                std::lock_guard<std::mutex> lock(mutex_); // Thread safe empty
                return IsEmptyUnlocked();
            }

            /**
             * @brief 检查队列是否已满。
             *
             * @return 如果队列中当前存储的元素数量等于最大可用容量，返回 true；否则返回 false。
             */
            // Check if the queue is full
            bool IsFull() const {
                std::lock_guard<std::mutex> lock(mutex_); // Thread safe full
                return IsFullUnlocked();
                // Alternative using current_size_: return current_size_ == capacity_ - 1;
            }

            /**
             * @brief 获取队列中当前存储的元素数量。
             *
             * @return 队列中当前存储的元素数量。
             */
            // Get the number of elements currently in the queue
            size_t Size() const {
                std::lock_guard<std::mutex> lock(mutex_); // Thread safe size
                return current_size_;
            }

            /**
             * @brief 获取队列的最大可用容量。
             *
             * @return 队列的最大可用容量（元素数量）。
             */
            // Get the maximum usable capacity of the queue
            size_t Capacity() const {
                return capacity_ - 1; // Return actual usable capacity
            }
        };

    } // namespace Memory
} // namespace LSX_LIB

#endif // LSX_LIB_MEMORY_CIRCULAR_QUEUE_H
