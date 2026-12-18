# LIBLSX 工具库 Thread 模块使用说明

## 先跑一个可验证的例子

**要做的事：把耗时工作移出主线程。** 先让线程进入运行态，用停止请求结束工作并等待退出；短任务交给线程池，读取 future 取得结果。

从项目根目录执行（先按[入门步骤](../README.md)配置 `build/check`；多配置生成器加 `--config Release` 和 `-C Release`）：

```sh
cmake --build build/check --target example_thread lsx_tests --parallel 2
(cd build/check && ctest -V -R '^example_thread$')
```

- **成功时：**能看到线程启动、定时任务和线程池输出，最后排空通信队列；不同线程的打印顺序不固定。
- **常见问题：**不要在工作线程里等待它自己退出。任务阻塞在外部 I/O 时，先安排可取消或有限等待的 I/O，再停止线程池。
- **跟着源码读：**[可执行演示](../../examples/example_thread.cpp) · [模块断言](../../examples/test_thread.cpp)。在 Linux x86 单配置构建中可运行 `./build/check/x86/bin/lsx_tests test_thread.cpp`；其他目标路径见[平台说明](../Platforms/README.md)。


### 先选要用的类

| 需求 | 入口 | 结束方式 |
|---|---|---|
| 启动一个带状态的后台任务 | `Thread/ThreadWrapper.h` 中的 `setTask()`、`start()` | 任务循环检查 `isStopRequested()`，外部调用 `stop()` |
| 延迟执行或按周期调度 | `Thread/Scheduler.h` 中的 `scheduleOnce()`、`schedulePeriodic()` | 外部调用 `shutdown()` |
| 用固定数量的工作线程执行一批任务 | `Thread/ThreadPool.h` 中的 `enqueue()` | `requestStop()` 停止接收，`shutdown()` 等待排空 |
| 把消息交给另一个线程处理 | `ICommunicator` 接口和[示例队列](../../examples/example_thread_queue.h) | `close()` 唤醒接收线程，`join()` 等待排空 |

`ThreadWrapper` 每次启动调用任务一次。已经进入任务函数的代码会继续运行。需要可暂停的循环时，让任务在合适的检查点读取状态，需要按周期执行时用 `Scheduler`。确保被引用的数据活到 `stop()` 返回。旧的 `start(true)` 参数仍可传入，工作线程由对象管理，外部 `stop()` 会等待其退出。任务可以请求停止，包装器由任务之外的所有者销毁。

`ThreadPool` 的模板 `enqueue()` 返回 `std::future`。调用 `get()` 可取结果，任务抛出的异常也由 `get()` 传递。停止后再提交会得到无效的 future，可先检查 `valid()`。工作线程发出的 `shutdown()` 请求只启动关闭，池对象由外部线程销毁。示例验证线程状态、两种调度、任务返回值及停止后拒绝提交。专项用例另验证重启、任务异常和并发关闭。


## 模块概述

LIBLSX 工具库的 Thread 模块旨在简化 C++ 多线程编程的复杂性，提供一套易于使用的线程管理工具。该模块包括以下几个核心组件：

* **ThreadWrapper**：用于封装和管理单个线程，提供线程的生命周期控制（启动、停止、暂停、恢复）和状态跟踪功能。
* **Scheduler**：基于 ThreadWrapper 实现的任务调度器，用于管理一次性延迟任务和周期性任务。
* **ThreadPool**：线程池实现类，继承自 IThreadPool 接口，用于管理多个工作线程并执行任务队列中的任务。
* **IThreadPool** 和 **ICommunicator**：抽象接口类，分别为线程池和线程间通信定义了标准接口，以便未来扩展。
* **ThreadState**：枚举类，定义了线程在其生命周期中可能处于的不同状态。

## ThreadWrapper 使用说明

### 功能描述

ThreadWrapper 类封装了 std::thread，提供线程的生命周期管理（启动、停止、暂停、恢复）和状态跟踪功能。支持绑定任意可调用对象作为线程任务，并使用原子标志和条件变量实现线程控制。

### 重新启动还是换任务？

* 任务自然返回后，可直接调用 `start()` 重用原任务。运行中想停下再执行同一任务，直接调用 `restart()`。
* 想换任务，最简单的做法是由同一个外部线程依次调用 `stop()`、`setTask(newWork)`、`start()`。显式 `stop()` 会解除发出停止请求时的绑定。
* 如果旧任务已返回、状态为 `STOPPED`，但另一个线程仍在 `stop()` 或 `restart()` 内等待它退出，此时新绑定会保留。`stop()` 返回后可用 `start()` 启动新任务；`restart()` 则会直接启动新任务。不要在任务仍运行或暂停时换绑。

### 任务绑定方式和支持类型

ThreadWrapper 支持以下四种任务绑定方式：

1. **Lambda 表达式 (Lambda Function)**：适合简单的、不需要复用的任务逻辑。
2. **自由函数 (Free Function)**：适用于独立的函数，包括带参数和不带参数的情况。
3. **类的成员函数 (Member Function)**：允许将类的成员函数作为任务。
4. **函数对象 (Function Object)**：支持将定义了 `operator()` 的对象作为任务。

### 无返回值任务绑定示例

`start()` 后直接 `stop()` 属于取消，任务可能还没执行。下面用 `promise` 发完成信号，在外部限时等候后再停止并回收线程。等待超时不代表可以强行终止业务代码；长任务仍应主动检查 `isStopRequested()`。

#### 1. Lambda 表达式

```cpp
#include "Thread/ThreadWrapper.h"
#include <iostream>
#include <future>
#include <functional>
#include <chrono>
#include <thread>

int main() {
    LSX_LIB::Thread::ThreadWrapper tw;
    auto run = [&](auto task, auto... args) {
        std::promise<void> done;
        auto result = done.get_future();
        tw.setTask([&] {
            std::invoke(task, args...);
            done.set_value();
        });
        tw.start();
        const auto status = result.wait_for(std::chrono::seconds(3));
        tw.stop(); // 等线程退出后，才能销毁上面的局部对象
        if (status != std::future_status::ready) std::cerr << "任务未按时完成\n";
        return status == std::future_status::ready;
    };

    // 绑定一个无参 lambda
    if (!run([]() {
        std::cout << "无参 Lambda 任务执行中..." << std::endl;
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
    })) return 1;

    // 绑定一个带参 lambda
    if (!run([](int x, std::string msg) {
        std::cout << "带参 Lambda 任务执行，参数 x=" << x << ", msg=" << msg << std::endl;
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
    }, 42, "Hello Lambda")) return 1;

    return 0;
}
```

#### 2. 自由函数

```cpp
#include "Thread/ThreadWrapper.h"
#include <iostream>
#include <future>
#include <functional>
#include <chrono>
#include <thread>

// 无参自由函数
void free_task() {
    std::cout << "无参自由函数任务执行中..." << std::endl;
    std::this_thread::sleep_for(std::chrono::milliseconds(500));
}

// 带参自由函数
void free_task_with_args(int x, std::string msg) {
    std::cout << "带参自由函数任务执行，参数 x=" << x << ", msg=" << msg << std::endl;
    std::this_thread::sleep_for(std::chrono::milliseconds(500));
}

int main() {
    LSX_LIB::Thread::ThreadWrapper tw;
    auto run = [&](auto task, auto... args) {
        std::promise<void> done;
        auto result = done.get_future();
        tw.setTask([&] {
            std::invoke(task, args...);
            done.set_value();
        });
        tw.start();
        const auto status = result.wait_for(std::chrono::seconds(3));
        tw.stop(); // 等线程退出后，才能销毁上面的局部对象
        if (status != std::future_status::ready) std::cerr << "任务未按时完成\n";
        return status == std::future_status::ready;
    };

    // 绑定无参自由函数
    if (!run(free_task)) return 1;

    // 绑定带参自由函数
    if (!run(free_task_with_args, 42, "Hello Free Function")) return 1;

    return 0;
}
```

#### 3. 类的成员函数

```cpp
#include "Thread/ThreadWrapper.h"
#include <iostream>
#include <future>
#include <functional>
#include <chrono>
#include <thread>
#include <string>

class Worker {
public:
    void member_task(int x) {
        std::cout << "成员函数任务执行，参数 x=" << x << ", name=" << name_ << std::endl;
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
    }

    std::string name_;
};

int main() {
    LSX_LIB::Thread::ThreadWrapper tw;
    auto run = [&](auto task, auto... args) {
        std::promise<void> done;
        auto result = done.get_future();
        tw.setTask([&] {
            std::invoke(task, args...);
            done.set_value();
        });
        tw.start();
        const auto status = result.wait_for(std::chrono::seconds(3));
        tw.stop(); // 等线程退出后，才能销毁上面的局部对象
        if (status != std::future_status::ready) std::cerr << "任务未按时完成\n";
        return status == std::future_status::ready;
    };
    Worker worker;
    worker.name_ = "WorkerInstance";

    // 绑定成员函数
    if (!run(&Worker::member_task, &worker, 42)) return 1;

    return 0;
}
```

#### 4. 函数对象

```cpp
#include "Thread/ThreadWrapper.h"
#include <iostream>
#include <future>
#include <functional>
#include <chrono>
#include <thread>

class TaskObject {
public:
    void operator()() const {
        std::cout << "函数对象任务执行（无参）..." << std::endl;
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
    }

    void operator()(int x) const {
        std::cout << "函数对象任务执行，参数 x=" << x << std::endl;
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
    }
};

int main() {
    LSX_LIB::Thread::ThreadWrapper tw;
    auto run = [&](auto task, auto... args) {
        std::promise<void> done;
        auto result = done.get_future();
        tw.setTask([&] {
            std::invoke(task, args...);
            done.set_value();
        });
        tw.start();
        const auto status = result.wait_for(std::chrono::seconds(3));
        tw.stop(); // 等线程退出后，才能销毁上面的局部对象
        if (status != std::future_status::ready) std::cerr << "任务未按时完成\n";
        return status == std::future_status::ready;
    };
    TaskObject task_obj;

    // 绑定无参函数对象
    if (!run(task_obj)) return 1;

    // 绑定带参函数对象
    if (!run(task_obj, 42)) return 1;

    return 0;
}
```

### 有返回值任务的处理方式

ThreadWrapper 本身不直接支持返回值任务，但可以通过以下方式实现：

1. **共享变量**：任务函数修改一个共享变量（使用互斥锁或原子操作保证线程安全）。
2. **回调函数**：任务完成时调用回调函数并传递结果。
3. **std::future 和 std::promise**：使用标准库的异步机制传递结果。

#### 使用 std::future 和 std::promise 示例

```cpp
#include "Thread/ThreadWrapper.h"
#include <iostream>
#include <chrono>
#include <thread>
#include <future>

int main() {
    std::promise<int> promise; // 用于传递返回值
    std::future<int> future = promise.get_future(); // 在主线程中获取 future

    LSX_LIB::Thread::ThreadWrapper tw;

    // 绑定任务，使用 lambda 捕获 promise
    tw.setTask([&promise]() {
        std::cout << "任务执行中，计算结果..." << std::endl;
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
        int result = 42; // 假设任务计算结果为 42
        promise.set_value(result); // 设置返回值
    });

    tw.start();

    // 在主线程中等待任务完成并获取结果
    try {
        int result = future.get(); // 阻塞等待结果
        std::cout << "获取到任务返回值: " << result << std::endl;
    } catch (const std::exception& e) {
        std::cerr << "获取任务结果失败: " << e.what() << std::endl;
    }

    tw.stop();

    return 0;
}
```

## Scheduler 使用说明

### 功能描述

Scheduler 类利用 ThreadWrapper 在后台线程中执行一次性或周期性任务。它允许用户提交一个函数，指定延迟时间或周期间隔，然后在独立的线程中执行这些任务。一次性任务结束后会自动释放线程资源。周期任务要求间隔大于 0 毫秒。Scheduler 在析构或调用 `shutdown()` 时请求停止仍在运行的任务。

### 任务提交方式和支持类型

在回调内调用 `shutdown()` 会请求停止当前整组任务，不会阻塞当前回调。仍在等待延迟的任务即使还没有进入工作线程，也会取消并自动释放捕获的对象。释放是异步的。已在运行的回调需要自行返回；若要确保这些回调已经退出，请在外部线程调用 `shutdown()`，再销毁回调引用的数据。

Scheduler 支持以下任务提交方式：

1. **Lambda 表达式**：适合简单的任务逻辑。
2. **自由函数**：适用于独立的任务函数。
3. **类的成员函数**：允许将类的成员函数作为任务。
4. **函数对象**：支持将定义了 `operator()` 的对象作为任务。

### 使用示例

#### 一次性延迟任务

```cpp
#include "Thread/Scheduler.h"
#include <iostream>
#include <chrono>
#include <thread>

// 自由函数任务
void once_task() {
    std::cout << "一次性任务执行于线程 " << std::this_thread::get_id() << std::endl;
}

int main() {
    LSX_LIB::Thread::Scheduler scheduler;

    std::cout << "调度一个一次性任务，延迟 2 秒执行..." << std::endl;
    scheduler.scheduleOnce(2000, once_task); // 提交自由函数

    // Scheduler 接收 void()。用 lambda 捕获把参数保存在任务里。
    scheduler.scheduleOnce(2000, [x = 42, msg = std::string("Hello Once")] {
        std::cout << "带参 lambda 任务执行，x=" << x << ", msg=" << msg << std::endl;
    });

    std::this_thread::sleep_for(std::chrono::seconds(3));
    scheduler.shutdown();

    return 0;
}
```

#### 周期性任务

首次回调立即尝试，后续间隔从上次回调**结束时**起算，并不是固定频率。下面使用独立的调度器，因为回调里调用 `shutdown()` 是向整组任务请求停止，不是单独取消当前任务。

```cpp
#include "Thread/Scheduler.h"
#include <iostream>
#include <chrono>
#include <thread>
#include <atomic>
#include <future>

// 自由函数任务
void periodic_task() {
    std::cout << "周期性任务执行于线程 " << std::this_thread::get_id() << std::endl;
}

int main() {
    std::promise<void> done;
    auto completed = done.get_future();
    std::atomic<int> counter{0};
    LSX_LIB::Thread::Scheduler scheduler;
    const int max_ticks = 5;
    scheduler.schedulePeriodic(1000, [&] {
        int current = ++counter;
        std::cout << "周期性任务执行，第 " << current << " 次" << std::endl;
        if (current == max_ticks) {
            scheduler.shutdown(); // 回调中只请求整组停止
            done.set_value();
        }
    });
    const auto status = completed.wait_for(std::chrono::seconds(10));
    scheduler.shutdown(); // 外部等待回调退出
    if (status != std::future_status::ready || counter != max_ticks) {
        std::cerr << "未按时完成 5 次调度\n";
        return 1;
    }
    return 0;
}
```

## ICommunicator：让接收线程正常退出

`ICommunicator` 只定义发送和注册回调的接口，不内置队列。运行 `example_thread` 的第四段演示时，使用的是[示例队列](../../examples/example_thread_queue.h)：

1. 给 `registerHandler()` 设置回调，然后用 `postMessage()` 依次投递 `Hello` 和 `Goodbye`。
2. 接收线程调用 `receive()`。回调在队列锁外执行；没有消息时，线程通过条件变量等待。
3. 发送端调用 `close()`，禁止后续投递并唤醒接收线程。接收线程处理完已入队的消息再返回。
4. 主线程调用 `join()`，此后才检查接收结果 `HelloGoodbye`。不要用固定时长的休眠代替等待；先 `join()` 再 `close()` 也可能一直阻塞。

这是单接收线程、内存队列示例，`close()` 和 `receive()` 是示例类的方法，并非抽象接口的新增 API。

## ThreadPool 使用说明

### 功能描述

ThreadPool 类继承自 IThreadPool 接口，用于管理多个工作线程并执行任务队列中的任务。它允许多个任务并发执行，并支持任务的异步提交和结果获取。

### 任务提交方式和支持类型

模板提交的普通参数按值保存。传左值时，任务接收副本；传右值时可一次性移交所有权（例如 `std::make_unique<int>(42)`）。如需修改原对象，显式使用 `std::ref(obj)`，并保证对象至少活到任务结束。任务队列不限制长度，持续高负载请在提交端限流。

ThreadPool 支持以下任务提交方式：

1. **无返回值无参数任务**：通过 `enqueue(std::function<void()>)` 提交。
2. **带返回值和参数任务**：通过模板函数 `enqueue(F&&, Args&&...)` 提交，支持任意可调用对象。

### 使用示例

#### 提交无返回值任务

```cpp
#include "Thread/ThreadPool.h"
#include <iostream>
#include <unistd.h>

void simple_task() {
    pthread_t tid = pthread_self();
    std::cout << "Simple Task started with ID: " << tid << std::endl;
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    std::cout << "Simple Task finished." << std::endl;
}

int main() {
    LSX_LIB::Thread::ThreadPool pool(2); // 创建一个包含 2 个线程的线程池

    pool.enqueue(simple_task);
    pool.enqueue(simple_task);

    return 0;
}
```

#### 提交带返回值任务

```cpp
#include "Thread/ThreadPool.h"
#include <iostream>
#include <future>
#include <string>

// 带返回值和参数的任务函数
int complex_task(int x, std::string msg) {
    std::cout << "Complex Task received x=" << x << ", msg=" << msg << std::endl;
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    return x * 2; // 返回计算结果
}

int main() {
    LSX_LIB::Thread::ThreadPool pool(2);

    // 提交带返回值任务并获取 future
    auto future1 = pool.enqueue(complex_task, 42, "Calculate Double");
    auto future2 = pool.enqueue([](std::string msg) { return msg + " from lambda"; }, "Hello");

    // 获取任务结果
    try {
        std::cout << "Result of complex_task: " << future1.get() << std::endl;
        std::cout << "Result of lambda task: " << future2.get() << std::endl;
    } catch (const std::exception& e) {
        std::cerr << "获取任务结果失败: " << e.what() << std::endl;
    }

    return 0;
}
```

## 注意事项

1. **线程安全**：ThreadWrapper 和 Scheduler 内部操作是线程安全的，但任务函数中访问共享数据时需自行处理同步。
2. **异常处理**：任务函数中的异常需自行捕获处理，未捕获的异常可能导致线程终止。
3. **资源管理**：使用完毕后需调用 `stop()` 或 `shutdown()` 确保线程资源正确释放。
4. **任务返回值**：ThreadWrapper 不直接支持返回值任务，需通过共享变量、回调或标准库异步机制实现。

## 总结

LIBLSX 工具库的 Thread 模块提供了一套功能完善的多线程编程工具，支持多种任务绑定方式和灵活的线程控制机制。通过 ThreadWrapper、Scheduler 和 ThreadPool，开发者可以高效地管理线程生命周期、调度任务并利用多核资源。


## v0.1.2 行为更新与最佳实践

### 周期任务请用 isStopRequested() 判断退出

ThreadWrapper 新增公开方法 `isStopRequested()`，stop/restart 请求后立即返回 true。周期性任务的循环应以它为退出条件：

```cpp
tw.setTask([&tw]() {
    while (!tw.isStopRequested()) {   // 推荐：立即响应停止请求
        do_work();
    }
});
```

不要以 `getState() == ThreadState::STOPPED` 作为任务循环的退出条件——STOPPED
状态要等任务返回后才写入，且不能保证线程局部对象已析构。在任务循环里等它会造成任务与 stop()
互相等待的死锁（v0.1.1 曾因此导致 Scheduler::shutdown 永久阻塞，已修复）。

### 任务执行模型

threadFunc 每次启动只执行一次绑定的任务；需要持续运行时请在任务内部自带循环
（如上例）。暂停/恢复检查发生在任务调用之间，对运行中的单次任务不生效。

### restart 已修复

v0.1.2 之前 restart() 内部先 stop()（清空任务）再 start()（要求任务非空），
顺序自相矛盾导致 restart 从未成功过。现已修复：restart 会保留当前绑定的任务，
停止旧线程后以同一任务重新启动，可直接使用：

```cpp
tw.setTask(work);
tw.start();
// ...
tw.restart();   // 以同一任务重新启动，无需重新 setTask
```
