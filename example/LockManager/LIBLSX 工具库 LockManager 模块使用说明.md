# LIBLSX 工具库 LockManager 模块使用说明

## 先跑一个可验证的例子

**要做的事：让多个线程安全修改同一份数据。** 在最小作用域内创建锁守卫，离开作用域自动解锁。读多写少可用共享锁，等待条件时总是复查谓词。

从项目根目录执行（先按[入门步骤](../README.md)配置 `build/check`；多配置生成器加 `--config Release` 和 `-C Release`）：

```sh
cmake --build build/check --target example_lock lsx_tests --parallel 2
(cd build/check && ctest -V -R '^example_lock$')
```

- **成功时：**计数结果为 2000，多锁转账保持总数，消费者取得通知携带的值。
- **常见问题：**不要持锁执行不可控的回调。多把锁统一加锁顺序，条件变量需要谓词，不能把单次唤醒当成条件必然成立。
- **跟着源码读：**[可执行演示](../../examples/example_lock.cpp) · [模块断言](../../examples/test_lock.cpp)。在 Linux x86 单配置构建中可运行 `./build/check/x86/bin/lsx_tests test_lock.cpp`；其他目标路径见[平台说明](../Platforms/README.md)。


### 用哪种锁

| 场景 | 写法 | 退出条件 |
|---|---|---|
| 同时只能有一个线程进入 | `LockGuard<std::mutex>` | 离开作用域自动解锁 |
| 多个读者共享，写者独占 | `SharedLockGuard<std::shared_mutex>` 读，`LockGuard<std::shared_mutex>` 写 | 所有访问使用同一把锁 |
| 一个操作要维护多份状态 | `MultiLockGuard<std::mutex, std::mutex>` | 把不同的锁一次交给守卫 |
| 等待数据就绪 | `Condition::wait(unique_lock, predicate)` | 生产者修改谓词后通知 |

条件变量的通知只负责唤醒。用同一把互斥锁保护布尔条件和数据，等待时由 `std::unique_lock` 释放并重新获取锁。示例用计数、共享读写、反序锁定和传递数据验证四类组件。专项用例覆盖递归锁、定时锁、三把锁、谓词和 `notify_all()`。


### 1. 模块简介

在现代 C++ 多线程编程中，对共享资源的并发访问是导致数据竞争和程序不稳定的主要原因。手动管理互斥量（mutex）的加锁和解锁操作繁琐且极易出错，尤其是在面对异常、多个互斥量嵌套获取或复杂逻辑流程时。

本 C++ 锁管理模块（`LSX_LIB::LockManager`）旨在彻底解决这些痛点。它提供了一套基于 RAII（Resource Acquisition Is Initialization）原则的、高度抽象的锁管理工具集。通过将锁的生命周期与 C++ 对象的生命周期绑定，本模块确保了资源的自动管理，从而极大地提升了并发代码的**安全性、可读性、健壮性和可维护性**。它利用 C++17 的最新标准特性，为独占锁、共享锁、多锁成组获取以及条件变量等并发原语提供了统一且异常安全的接口。

### 2. 核心特性深入解析

#### 2.1 RAII (Resource Acquisition Is Initialization) 封装

RAII 是 C++ 中一种强大的资源管理范式。其核心思想是：将资源的生命周期与对象的生命周期绑定。当一个对象被创建时，它获取资源（例如，加锁互斥量）；当对象被销毁时（无论是正常作用域结束、函数返回还是异常抛出），其析构函数会自动释放资源（例如，解锁互斥量）。

* **解决的问题**:
    * **资源泄漏**: 避免因忘记调用 `unlock()` 或在代码路径中途（如 `return` 语句前、异常抛出时）遗漏解锁，导致互斥量永久锁定。
    * **异常安全**: 即使在临界区代码中抛出异常，RAII 锁对象也能保证其析构函数被调用，从而正确释放互斥量，避免死锁。
    * **代码可读性**: 开发者无需关注显式的 `lock()` 和 `unlock()` 调用，代码变得更加简洁和专注。
* **底层机制**: 本模块的 RAII 锁类（`LockGuard`、`SharedLockGuard`、`MultiLockGuard`）底层分别封装了 C++ 标准库的 `std::unique_lock`、`std::shared_lock` 和 `std::scoped_lock`，这些标准库组件本身就是 RAII 容器，提供了经过高度优化和测试的实现。

#### 2.2 多种锁类型支持

本模块通过模板化设计，能够支持 C++ 标准库提供的各种互斥量类型：

* **`std::mutex` (独占互斥量)**: 最常用的互斥量，非递归。一旦被锁定，除非被同一线程解锁，否则其他线程都无法锁定。
* **`std::recursive_mutex` (递归互斥量)**: 允许同一个线程多次锁定它（递归加锁）。每次加锁都需要对应的解锁操作才能完全释放。适用于某些递归函数内部需要访问共享资源的情况，但应谨慎使用，因为它可能隐藏设计缺陷并带来性能开销。
* **`std::timed_mutex` (定时互斥量)**: 独占互斥量，支持在指定时间内尝试获取锁。如果超时，则返回失败。
* **`std::shared_mutex` (共享互斥量 / 读写锁)**: 实现读写者模式。允许多个线程同时以“共享”模式（读锁）获取锁，但只允许一个线程以“独占”模式（写锁）获取锁。当有写锁时，所有读锁和写锁都无法获取。当有读锁时，写锁无法获取。适用于读操作远多于写操作的场景。
* **`std::shared_timed_mutex` (定时共享互斥量)**: 支持定时尝试获取读锁或写锁的共享互斥量。

#### 2.3 死锁避免 (使用 `MultiLockGuard`)

死锁是并发编程中最棘手的问题之一。它发生在两个或多个线程无限期地等待彼此释放资源时。最常见的死锁场景是“循环等待”：线程 A 持有资源 X 并等待资源 Y，同时线程 B 持有资源 Y 并等待资源 X。

本模块的 `LSX_LIB::LockManager::MultiLockGuard` 类通过以下机制从根本上解决多锁场景的死锁问题：

* **成组获取**: 构造成功时已持有整组互异的互斥量，不是一次不可分割的硬件操作；多把锁需满足 Lockable（包括 try_lock），单把只需 BasicLockable。
* **底层 `std::scoped_lock`**: 它内部使用了 C++17 引入的 `std::scoped_lock`。`std::scoped_lock` 在底层采用了一种死锁避免算法（类似于 `std::lock`）。该算法会尝试获取所有互斥量，如果未能成功获取所有互斥量（即发生竞争），它会释放所有已获取的互斥量，并再次尝试，直到所有互斥量都被成功获取。这有效地打破了循环等待的条件。

**重要性**: 虽然手动遵循一致的锁获取顺序是避免死锁的首要法则，但对于需要同时获取多个锁的复杂场景，或当锁的顺序难以静态确定时，`MultiLockGuard` 提供了一种更安全、更简洁的解决方案。

#### 2.4 条件变量支持 (使用 `Condition`)

条件变量是实现线程间协作和同步的强大工具。它允许线程在某个条件不满足时挂起等待，并在条件满足时被其他线程通知而恢复执行。

本模块的 `LSX_LIB::LockManager::Condition` 类封装了 `std::condition_variable_any`，使其能够与任何满足 `BasicLockable` 要求的锁类型（包括 `std::unique_lock<std::mutex>` 和 `std::shared_lock<std::shared_mutex>`）配合使用。

* **工作原理**:
    1.  **等待 (Wait)**: 当一个线程调用 `wait()` 时，它会原子性地执行以下操作：
        * 释放它当前持有的互斥量（允许其他线程进入临界区改变条件）。
        * 进入休眠状态，直到被唤醒。
        * 被唤斥量唤醒后，它会重新尝试获取互斥量，如果成功，则从 `wait()` 返回。
    2.  **通知 (Notify)**: 当另一个线程改变了共享条件后，它会调用 `notify_one()` 或 `notify_all()` 来唤醒一个或所有等待该条件变量的线程。
* **谓词的重要性**: `wait(lock, pred)` 重载函数接受一个谓词（通常是 Lambda 表达式）。这个谓词在每次唤醒后都会被评估。如果谓词为假，线程会再次进入等待状态。这对于避免“虚假唤醒”（spurious wakeups）至关重要。虚假唤醒是指线程在没有被明确通知的情况下被唤醒，或在条件不满足时被唤醒。使用谓词可以确保只有在条件真正满足时，线程才会继续执行。
* **避免“丢失的唤醒”**: `wait()` 方法通过原子操作确保了在释放互斥量到进入等待状态之间不会错过任何 `notify()` 调用。

#### 2.5 统一命名空间与 C++17 兼容性

所有模块的类都封装在 `LSX_LIB::LockManager` 命名空间下，避免命名冲突并提供清晰的组织结构。

模块完全遵循 C++17 标准，并利用了以下关键特性：

* **`if constexpr`**: 用于编译时分支选择，根据模板参数的类型进行不同的代码生成，例如检查底层互斥量能否用传入的时长类型调用 `try_lock_for`。这使得代码更简洁、更高效。
* **`std::scoped_lock`**: C++17 引入，用于多锁成组获取，其死锁避免机制已在前述章节详细说明。
* **`std::is_same_v`**: C++17 引入，是 `std::is_same<T, U>::value` 的便捷别名。

### 3. 项目结构

为实现头文件与源文件的合理分离，同时兼顾 C++ 模板的编译特性，模块采用如下结构：

```
LIBLSX/
├── include/LockManager/
│   ├── LockGuard.h         // 独占锁的 RAII 封装，模板类，所有代码在头文件中。
│   ├── SharedLockGuard.h   // 共享锁的 RAII 封装，模板类，所有代码在头文件中。
│   ├── MultiLockGuard.h    // 多锁同时加锁封装，模板类，所有代码在头文件中。
│   └── Condition.h         // 条件变量封装的声明，包含模板方法（wait）的实现。
└── src/LockManager/
    └── Condition.cpp       // 条件变量非模板方法（notify_one, notify_all）的实现。
```

**解释**:
* **模板类头文件专用**: C++ 编译器在编译使用模板的代码时，需要访问模板的完整定义（包括其成员函数的实现）才能实例化特定类型的模板。因此，`LockGuard`、`SharedLockGuard` 和 `MultiLockGuard` 的所有代码都必须放置在头文件中。
* **`Condition` 的分离**: `Condition` 类本身不是模板，但其 `wait` 方法是函数模板。为了使其函数模板的实现可见，这些方法仍需保留在 `Condition.h` 中。而其非模板方法 `notify_one()` 和 `notify_all()` 则可以安全地分离到 `Condition.cpp` 文件，以实现更清晰的声明与定义分离。

### 4. 环境要求

* **C++17 兼容编译器**:
    * **GCC**: 推荐版本 7.1 或更高（GCC 7.1 是第一个完全支持 C++17 的版本）。
    * **Clang**: 推荐版本 5.0 或更高。
    * **Microsoft Visual C++ (MSVC)**: Visual Studio 2017 (v15.3) 或更高版本，确保选择 C++17 语言标准。
* **多线程支持**: 您的操作系统和编译器工具链必须支持 POSIX 线程（如 Linux, macOS）或 Windows 线程 API。通常情况下，只要编译器支持 C++11 及以上标准，`std::thread` 和其他并发原语就已默认集成。

### 5. 集成到您的项目

在上层 CMake 项目用 `add_subdirectory(path/to/liblsx liblsx)` 接入库，再用 `target_link_libraries(your_target PRIVATE lsx_static)` 链接。若配置只构建动态库，把目标改为 `lsx_shared`。在代码里按需包含 `LockManager/LockGuard.h`、`LockManager/SharedLockGuard.h`、`LockManager/MultiLockGuard.h` 或 `LockManager/Condition.h`。

### 6. 核心组件使用指南

以下是每个核心组件的详细用法、示例、用例和注意事项。

#### 6.1 `LSX_LIB::LockManager::LockGuard<MutexType>` (独占锁)

* **用途**: 对共享数据提供最基本的独占访问控制。
* **模板参数**: `MutexType` 可以是 `std::mutex`, `std::recursive_mutex`, `std::timed_mutex` 等。
* **构造函数**:
    * `explicit LockGuard(MutexType& m)`: 构造时立即阻塞并获取 `m` 的所有权。
    * `LockGuard(MutexType& m, std::defer_lock_t)`: 构造时不立即获取锁，而是将 `m` 的所有权延迟管理。这对于需要在对象创建后手动调用 `try_lock()` 非常有用。若要配合 `std::lock()`，请直接使用延迟构造的 `std::unique_lock`。
* **成员函数**:
    * `bool try_lock()`: 尝试非阻塞地获取锁。如果成功，返回 `true`；否则返回 `false`。仅当 `LockGuard` 对象处于延迟锁定状态时（通过 `std::defer_lock_t` 构造）才可调用。
    * `template <typename Rep, typename Period> bool try_lock_for(const std::chrono::duration<Rep, Period>& timeout)`: 用 `std::defer_lock` 构造且尚未持锁时调用。获取锁返回 `true`，否则返回 `false`。
        * 如果底层互斥量能调用 `m.try_lock_for(timeout)`（允许隐式转换），就把时长交给它，不限于标准库的定时互斥量。
        * 否则只立即调用一次 `m.try_lock()`，不等待、不重试，因此底层需要支持这个方法。例：自定义锁的定时接口只接受 `std::chrono::milliseconds`，传入 `std::chrono::milliseconds(10)` 会走定时接口，传入 `std::chrono::microseconds(100)` 则不会。编译器看的是时长**类型**，不会自动把微秒截断成整毫秒。
    * `bool owns_lock() const noexcept`: 返回 `true` 如果当前 `LockGuard` 对象持有互斥量的所有权，否则返回 `false`。
* **示例**:

    ```cpp
    #include "LockManager/LockGuard.h"
    #include <iostream>
    #include <thread>
    #include <vector>
    #include <mutex>
    #include <chrono> // For std::chrono::milliseconds

    std::mutex g_common_mutex;
    int g_shared_counter = 0;

    void worker_function() {
        // LockGuard 构造时锁定 g_common_mutex
        LSX_LIB::LockManager::LockGuard<std::mutex> lock(g_common_mutex);
        
        // 临界区代码：只有当前线程能访问 g_shared_counter
        g_shared_counter++;
        std::cout << "Thread ID: " << std::this_thread::get_id() 
                  << ", Counter: " << g_shared_counter << std::endl;
        
        // LockGuard 离开作用域时，g_common_mutex 自动解锁
    }

    std::timed_mutex g_timed_m;
    void timed_lock_worker() {
        std::cout << "Thread " << std::this_thread::get_id() << " attempting timed lock..." << std::endl;
        // 使用 std::defer_lock 延迟加锁
        LSX_LIB::LockManager::LockGuard<std::timed_mutex> lock(g_timed_m, std::defer_lock);

        if (lock.try_lock_for(std::chrono::milliseconds(100))) {
            // 成功在100ms内获取锁
            std::cout << "Thread " << std::this_thread::get_id() << " acquired timed_mutex." << std::endl;
            std::this_thread::sleep_for(std::chrono::milliseconds(200)); // 模拟工作
        } else {
            // 100ms内未能获取锁
            std::cout << "Thread " << std::this_thread::get_id() << " failed to acquire timed_mutex (timeout)." << std::endl;
        }
    }

    // int main() {
    //     std::vector<std::thread> threads;
    //     for (int i = 0; i < 10; ++i) {
    //         threads.emplace_back(worker_function);
    //     }
    //     for (auto& t : threads) {
    //         t.join();
    //     }
    //     std::cout << "Final counter: " << g_shared_counter << std::endl;

    //     std::thread t1(timed_lock_worker);
    //     std::thread t2(timed_lock_worker);
    //     t1.join();
    //     t2.join();
    //     return 0;
    // }
    ```
* **高级用例**:
    * **递归锁**: 如果一个函数可能递归调用自身，且在每次调用中都需要获取同一个互斥量，可以使用 `std::recursive_mutex`。但通常情况下，递归锁应避免，因为它可能掩盖不当的设计模式，并引入不必要的复杂性。
    * **条件变量配合**: `Condition` 的 `wait()` 要求传入对象满足 BasicLockable（需提供 lock()/unlock()）。请直接使用 `std::unique_lock<std::mutex>` 配合（见 2.4 节）；`LockGuard` 本身不暴露 lock()/unlock()，不能直接传给 Condition::wait。

#### 6.2 `LSX_LIB::LockManager::SharedLockGuard<SharedMutexType>` (共享锁)

* **用途**: 实现读写锁模式，允许多个线程同时以共享模式（读锁）访问资源，而写入者需要独占访问。
* **模板参数**: `SharedMutexType` 可以是 `std::shared_mutex` 或 `std::shared_timed_mutex`。
* **构造函数**:
    * `explicit SharedLockGuard(SharedMutexType& m)`: 构造时阻塞并以共享模式获取 `m`。
    * `SharedLockGuard(SharedMutexType& m, std::defer_lock_t)`: 构造时不立即获取锁，延迟管理。
* **成员函数**:
    * `bool try_lock_shared()`: 尝试非阻塞地获取共享锁。
    * `template <typename Rep, typename Period> bool try_lock_shared_for(const std::chrono::duration<Rep, Period>& timeout)`: 尝试在指定超时时间内获取共享锁。有对应的限时共享接口则使用它，否则仅立即尝试一次。
    * `bool owns_lock() const noexcept`: 返回 `true` 如果当前对象持有共享锁。
* **示例**:

    ```cpp
    #include "LockManager/SharedLockGuard.h"
    #include "LockManager/LockGuard.h" // 用于写锁
    #include <iostream>
    #include <thread>
    #include <shared_mutex>
    #include <vector>
    #include <string>

    std::shared_mutex g_shared_data_mutex;
    std::string g_data = "initial";

    void reader_task(int id) {
        // 获取共享（读）锁
        LSX_LIB::LockManager::SharedLockGuard<std::shared_mutex> reader_lock(g_shared_data_mutex);
        std::cout << "Reader " << id << " is reading: " << g_data << std::endl;
        std::this_thread::sleep_for(std::chrono::milliseconds(50)); // 模拟读取时间
    } // 读锁自动释放

    void writer_task(int id, const std::string& new_data) {
        // 获取独占（写）锁 (注意：这里需要 LockGuard，因为它使用 std::shared_mutex 的独占模式)
        LSX_LIB::LockManager::LockGuard<std::shared_mutex> writer_lock(g_shared_data_mutex);
        std::cout << "Writer " << id << " is writing new data..." << std::endl;
        g_data = new_data;
        std::this_thread::sleep_for(std::chrono::milliseconds(100)); // 模拟写入时间
        std::cout << "Writer " << id << " finished writing." << std::endl;
    } // 写锁自动释放

    // int main() {
    //     std::vector<std::thread> threads;
    //     // 多个读者可以并发执行
    //     for (int i = 0; i < 3; ++i) {
    //         threads.emplace_back(reader_task, i + 1);
    //     }
    //     // 写入者会阻塞所有读者和其它写入者
    //     threads.emplace_back(writer_task, 1, "new data set 1");
    //     // 更多的读者
    //     for (int i = 3; i < 6; ++i) {
    //         threads.emplace_back(reader_task, i + 1);
    //     }
    //     threads.emplace_back(writer_task, 2, "final data set");

    //     for (auto& t : threads) {
    //         t.join();
    //     }
    //     std::cout << "Final data: " << g_data << std::endl;
    //     return 0;
    // }
    ```
* **用例**: 数据库连接池、缓存系统、配置读取等场景，其中读取操作远多于写入操作。

#### 6.3 `LSX_LIB::LockManager::MultiLockGuard<Mutexes...>` (多锁)

* **用途**: 成组获取多把互异的互斥量，避免该组锁之间产生死锁。外部嵌套的锁仍需遵守一致的顺序。
* **模板参数**: `Mutexes...` 是一个可变参数模板，可以接受任意数量和类型的互斥量（如 `std::mutex`, `std::shared_mutex`, `std::recursive_mutex` 等）的引用。
* **构造函数**:
    * `explicit MultiLockGuard(Mutexes&... ms)`: 构造时，它会尝试成组获取所有传入的互斥量 `ms...`。如果无法同时获取所有锁，它会释放已获取的锁并重试，直至成功。
* **示例**:

    ```cpp
    #include "LockManager/MultiLockGuard.h"
    #include <iostream>
    #include <thread>
    #include <mutex>
    #include <vector>

    std::mutex m1, m2; // 两个互斥量
    int balance1 = 100, balance2 = 200;

    void transfer(int id, int amount, int& from_balance, int& to_balance, std::mutex& m_from, std::mutex& m_to) {
        std::cout << "Thread " << id << " attempting transfer..." << std::endl;
        // 使用 MultiLockGuard 成组获取两个互斥量
        // std::scoped_lock (MultiLockGuard 内部) 会处理死锁避免
        LSX_LIB::LockManager::MultiLockGuard<std::mutex, std::mutex> lock_pair(m_from, m_to);

        if (from_balance >= amount) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10)); // 模拟处理时间
            from_balance -= amount;
            to_balance += amount;
            std::cout << "Thread " << id << ": Transfer successful! Bal1=" << from_balance << ", Bal2=" << to_balance << std::endl;
        } else {
            std::cout << "Thread " << id << ": Transfer failed (insufficient funds)!" << std::endl;
        }
        // lock_pair 离开作用域，两个互斥量自动解锁
    }

    // int main() {
    //     std::vector<std::thread> threads;
    //     threads.emplace_back(transfer, 1, 30, std::ref(balance1), std::ref(balance2), std::ref(m1), std::ref(m2));
    //     threads.emplace_back(transfer, 2, 80, std::ref(balance2), std::ref(balance1), std::ref(m2), std::ref(m1)); // 故意颠倒锁顺序，MultiLockGuard 依然能处理
    //     threads.emplace_back(transfer, 3, 20, std::ref(balance1), std::ref(balance2), std::ref(m1), std::ref(m2));

    //     for (auto& t : threads) {
    //         t.join();
    //     }
    //     std::cout << "Final Bal1: " << balance1 << ", Final Bal2: " << balance2 << std::endl;
    //     return 0;
    // }
    ```
* **用例**: 银行转账、数据库事务等需要同时修改多个共享资源且保证原子性的场景。

#### 6.4 `LSX_LIB::LockManager::Condition` (条件变量)

* **用途**: 线程间协作，实现等待-通知机制。一个或多个线程可以等待某个条件变为真，而另一个线程在条件满足时通知等待的线程。
* **依赖**: 必须与 RAII 锁（通常是 `std::unique_lock<std::mutex>` 或 `std::shared_lock<std::shared_mutex>`）配合使用。
* **成员函数**:
    * `template <typename LockType> void wait(LockType& lock)`: 使当前线程原子性地释放 `lock`，进入休眠状态。当被通知（`notify_one` 或 `notify_all`）或虚假唤醒时，线程会恢复执行并尝试重新获取 `lock`。
    * `template <typename LockType, typename Predicate> void wait(LockType& lock, Predicate pred)`: 推荐的 `wait` 方法。与上一个 `wait` 类似，但会在每次唤醒后评估 `pred`。只有当 `pred` 返回 `true` 时，线程才会从 `wait` 返回。这有效地处理了虚假唤醒。
    * `void notify_one() noexcept`: 唤醒一个（如果存在的话）正在等待该条件变量的线程。
    * `void notify_all() noexcept`: 唤醒所有（如果存在的话）正在等待该条件变量的线程。
* **示例**: 生产者-消费者模型

    `wait` 返回时已经重新持有队列锁。只在锁内检查停止条件、取出消息并记录当时的队列长度，退出作用域后再打印和处理。这样即使一个消费者要忙 200 毫秒，其他线程仍可操作队列。日志里的长度是当时的快照，不是打印时的实时值。线程调度可能让消费日志先于对应的生产日志出现。

    ```cpp
    #include "LockManager/Condition.h"
    #include <iostream>
    #include <thread>
    #include <vector>
    #include <deque>
    #include <cstddef>
    #include <mutex>
    #include <chrono>

    std::deque<int> g_messages; // 共享队列
    std::mutex g_queue_mutex;   // 保护队列的互斥量
    LSX_LIB::LockManager::Condition g_producer_condition; // 生产者通知消费者
    bool g_stop_producing = false;

    // 用独立的锁防止多线程输出交错。调用时不持有队列锁。
    std::mutex g_log_mutex;
    template<typename... Args>
    void log_line(const Args&... args) {
        std::lock_guard<std::mutex> guard(g_log_mutex);
        (std::cout << ... << args) << '\n';
    }

    void producer_thread() {
        for (int i = 0; i < 5; ++i) {
            std::size_t queued;
            {
                std::lock_guard<std::mutex> guard(g_queue_mutex);
                g_messages.push_back(i);
                queued = g_messages.size();
            }
            g_producer_condition.notify_one(); // 通知一个消费者有新数据
            log_line("Producer: Produced ", i, ". Queue size: ", queued);
            std::this_thread::sleep_for(std::chrono::milliseconds(100)); // 模拟生产耗时
        }
        { // 生产者结束信号
            std::unique_lock<std::mutex> ul(g_queue_mutex);
            g_stop_producing = true;
        }
        g_producer_condition.notify_all(); // 通知所有消费者可以停止了
        log_line("Producer finished.");
    }

    void consumer_thread(int id) {
        log_line("Consumer ", id, " started.");
        while (true) {
            int message;
            std::size_t remaining;
            {
                std::unique_lock<std::mutex> ul(g_queue_mutex);
                g_producer_condition.wait(ul, [] {
                    return !g_messages.empty() || g_stop_producing;
                });
                // 收到停止信号后仍要取完剩余消息；break 同样会释放锁。
                if (g_stop_producing && g_messages.empty()) {
                    break;
                }
                message = g_messages.front();
                g_messages.pop_front();
                remaining = g_messages.size();
            }
            log_line("Consumer ", id, ": Consumed ", message, ". Remaining in queue: ", remaining);
            std::this_thread::sleep_for(std::chrono::milliseconds(200)); // 模拟消费耗时
        }
        log_line("Consumer ", id, ": Stop signal received and queue empty. Exiting.");
    }

    // int main() {
    //     std::vector<std::thread> threads;
    //     threads.emplace_back(producer_thread);
    //     threads.emplace_back(consumer_thread, 1);
    //     threads.emplace_back(consumer_thread, 2);

    //     for (auto& t : threads) {
    //         t.join();
    //     }
    //     std::cout << "All threads finished." << std::endl;
    //     return 0;
    // }
    ```
* **用例**: 生产者-消费者模型、线程池中等待任务、事件驱动系统等待事件等。

### 7. 编译项目

运行本页开头的 CMake 命令可编译和验证四种锁示例。集成自己的应用时沿用第 5 节的库目标，`Condition` 链接所需的实现会由 liblsx 提供。

### 8. 并发编程最佳实践与考量

除了核心组件的使用，理解和应用并发编程的最佳实践同样重要，以确保您的程序性能优异且无 bug。

* **RAII 原则的彻底应用**: 始终使用 RAII 封装来管理锁。避免任何裸露的 `lock()`/`unlock()` 调用。这不仅提高了代码的异常安全性，也显著提升了可读性和可维护性。
* **一致的锁获取顺序（Lock Ordering）**:
  这是避免死锁的黄金法则。当一个线程需要获取多个互斥量时，所有线程都必须以相同的、预定义的顺序获取这些互斥量。
    * **示例**: 如果线程 A 需要获取 `m1` 和 `m2`，它应该先获取 `m1`，再获取 `m2`。那么所有其他需要获取 `m1` 和 `m2` 的线程也必须遵循这个顺序。
    * **`MultiLockGuard` 的优势**: `MultiLockGuard` 内部的 `std::scoped_lock` 封装了死锁避免算法，它会在内部自动尝试按照某种顺序获取所有锁，如果失败则回滚并重试，从而打破循环等待。这使得您在同时需要获取多个锁时，即使不严格定义外部获取顺序，也能有效避免死锁。但即便如此，良好的设计仍然建议尽可能在逻辑上保持一致的锁顺序。
* **死锁检测工具**: 对于复杂的并发程序，手动发现死锁可能非常困难。可以利用专门的工具进行辅助分析：
    * **Valgrind + Helgrind**: Linux 下强大的内存和线程错误检测工具集。Helgrind 可以检测潜在的数据竞争和死锁。
    * **Google ThreadSanitizer (TSan)**: Clang/GCC 提供的一个运行时工具，可以非常有效地检测数据竞争、死锁和其他线程相关问题。
* **锁的粒度**:
    * **粗粒度锁 (Coarse-grained Locking)**: 使用一个大的互斥量保护大量共享数据。优点是实现简单，不易出错。缺点是并发性差，即使不同线程访问不冲突的数据部分，也可能被阻塞。
    * **细粒度锁 (Fine-grained Locking)**: 使用多个小的互斥量分别保护数据结构的不同部分。优点是并发性高。缺点是实现复杂，更容易引入死锁或数据竞争。
    * 平衡点**: 在设计时，应仔细权衡锁的粒度和并发性需求。通常从粗粒度锁开始，只在性能瓶颈出现时，才考虑引入更细粒度的锁。
* **避免不必要的锁**: 如果数据是线程私有的，或者只读且在程序初始化后不再修改（const），则不需要加锁。过度加锁会引入不必要的同步开销。
* **条件变量与谓词**:
    * **避免虚假唤醒**: 始终使用带谓词的 `wait()` 方法 (`wait(lock, pred)`)。即使没有收到 `notify()` 调用，线程也可能被操作系统或编译器“虚假唤醒”。谓词会确保在条件真正满足之前，线程不会从 `wait()` 返回。
    * **原子操作**: `wait()` 方法内部原子地释放互斥量并进入等待，醒来后再重新获取互斥量，确保了条件检查和等待过程中的数据一致性，避免了“丢失的唤醒”问题。
* **性能考量**:
    * **锁竞争**: 锁竞争是并发程序性能下降的主要原因。当多个线程频繁地尝试获取同一个锁时，会导致大量线程上下文切换和阻塞。
    * **缓存失效 (Cache Coherence)**: 锁操作可能导致处理器核心之间的缓存失效，增加内存访问延迟。
    * **伪共享 (False Sharing)**: 这是一个更高级的性能问题。当多个线程访问不同但位于同一 CPU 缓存行中的数据时，即使这些数据本身没有冲突，也可能导致缓存行的来回弹跳，降低性能。
    * **基准测试**: 在优化并发代码时，始终进行基准测试和性能分析，以确定真正的瓶颈所在。
* **异常安全**: 本模块的设计天然支持异常安全。无论临界区内是否发生异常，只要 `LockGuard` 或其同类对象离开作用域，其析构函数就会被调用，从而保证互斥量被正确解锁。
* **`noexcept` 声明的意义**: 为析构函数和某些确定不抛出异常的函数添加 `noexcept` 声明，是向编译器和用户提供的强保证。这有助于编译器进行优化，并可以影响异常处理程序的行为。例如，如果一个函数的析构函数被标记为 `noexcept`，编译器可以更自由地优化代码，因为它知道不需要为这个析构函数生成异常处理代码。

### 9. 常见问题与故障排除

* **编译错误 `undefined reference to ...`**:
    * **问题**: 在链接阶段，编译器报告找不到 `LSX_LIB::LockManager::Condition::notify_one()` 或 `LSX_LIB::LockManager::Condition::notify_all()` 的定义。
    * **原因**: 这几乎总是因为您没有将 `src/LockManager/Condition.cpp` 文件正确地编译并链接到您的程序中。
    * **解决方案**: 确保您的构建系统（Makefile, CMake, IDE 项目设置）包含 `Condition.cpp` 作为源文件。参考第 7 节的编译命令。
* **程序运行时卡死 (死锁)**:
    * **问题**: 程序在多线程执行过程中停止响应，没有崩溃，但也没有继续执行。
    * **原因**: 最常见的原因是死锁。线程 A 持有锁 X 等待锁 Y，同时线程 B 持有锁 Y 等待锁 X。
    * **解决方案**:
        1.  **审查锁获取顺序**: 仔细检查所有涉及多个互斥量的代码路径，确保所有线程都遵循一致的锁获取顺序。这是最重要的死锁预防策略。
        2.  **利用 `MultiLockGuard`**: 对于同时需要获取多个锁的场景，优先使用 `LSX_LIB::LockManager::MultiLockGuard`。它内置了死锁避免算法。
        3.  **调试器**: 使用调试器（如 GDB, Visual Studio Debugger）暂停程序，检查各个线程的调用堆栈和它们当前正在等待哪个互斥量。这通常能快速定位死锁源。
        4.  **专门工具**: 使用 Valgrind (Helgrind) 或 Google ThreadSanitizer (TSan) 等工具，它们可以在运行时自动检测数据竞争和死锁。
* **条件变量行为异常 (虚假唤醒)**:
    * **问题**: 线程在条件尚未满足时就被 `wait()` 唤醒，并错误地执行了后续逻辑。
    * **原因**: `std::condition_variable_any::wait` 可能会发生虚假唤醒。如果不使用谓词，线程会在被唤醒后不检查条件直接继续执行。
    * **解决方案**: **始终使用带谓词的 `wait` 方法**：`cond.wait(lock, []{ return condition_is_met; });`。确保谓词准确反映了线程等待的条件。

---