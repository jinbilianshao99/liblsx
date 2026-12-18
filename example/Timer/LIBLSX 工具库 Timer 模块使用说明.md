# LIBLSX 工具库 Timer 模块使用说明

## 先跑一个可验证的例子

**要做的事：周期采样、延迟动作和超时判断。** 用 TimerWheel 调度任务并保存句柄，不再需要时取消；Stopwatch 测已用时间，Deadline 判断剩余时间。

从项目根目录执行（先按[入门步骤](../README.md)配置 `build/check`；多配置生成器加 `--config Release` 和 `-C Release`）：

```sh
cmake --build build/check --target example_timer lsx_tests --parallel 2
(cd build/check && ctest -V -R '^example_timer$')
```

- **成功时：**看到“调度、取消、计时与截止时间验证通过”；实际耗时会随调度负载变化。
- **常见问题：**周期任务不要执行长阻塞操作。取消不能撤回已进入回调的操作，销毁捕获对象前要确认相关工作已经退出。
- **跟着源码读：**[可执行演示](../../examples/example_timer.cpp) · [模块断言](../../examples/test_timer.cpp)。在 Linux x86 单配置构建中可运行 `./build/check/x86/bin/lsx_tests test_timer.cpp`；其他目标路径见[平台说明](../Platforms/README.md)。


### 调度和计时使用不同对象

`TimerWheel` 执行一次性与周期回调。记录 `scheduleOnce/schedulePeriodic` 返回的 `TimerId` 并检查 `isValid()`。只有手上有句柄才能精确取消某个任务。回调在同一个定时器工作线程串行运行，回调只做短工作或把耗时任务交给线程池。外部线程调用 `shutdown()` 会等待工作线程退出。回调内可调用 `shutdown()` 请求停止，实例关闭后不可再次启动。定时器对象由回调之外的所有者销毁。

`Stopwatch` 适合测耗时，可用毫秒、微秒或浮点秒读取并用 `restart()` 重置。 `Deadline` 适合决定还能等待多久，剩余时间单位是毫秒，非正的初始期限表示永不超时，`remainingMs()` 返回 `-1`。示例用 future 等待两类回调，验证取消、关闭、计时重启和期限。专项用例验证回调内新增和取消定时器。


---

## 目录

1. [模块概述](#模块概述)
2. [模块架构](#模块架构)
3. [构建与引入](#构建与引入)
4. [TimerWheel 使用说明](#timerwheel-使用说明)
5. [Stopwatch 使用说明](#stopwatch-使用说明)
6. [Deadline 使用说明](#deadline-使用说明)
7. [与 Scheduler 的选型对比](#与-scheduler-的选型对比)
8. [常见错误用法与规避](#常见错误用法与规避)

---

## 模块概述

Timer 模块提供基于**单工作线程**的多定时器管理，以及计时/超时工具。与 Thread 模块
的 Scheduler（一任务一线程）相比，TimerWheel 用一个线程驱动任意数量的定时器，
适合大规模定时需求（嵌入式场景下尤其重要）。

核心特性：

* **单线程驱动多定时器**：内部按截止时间排序，并按 ID 索引取消，新增/取消随时打断重排。
* **一次性 + 周期性**：scheduleOnce 触发一次，schedulePeriodic 按间隔循环。
* **回调内操作安全**：回调中可 cancel 自己/其它定时器、可再次调度，不会死锁。
* **RAII 生命周期**：外部析构自动 shutdown 并等待回调退出；不要让回调无限等待。
* **线程安全**：调度器允许并发调用；Stopwatch 的读取、复制和重置使用原子起点快照。析构前仍需停止其他调用方。

---

## 模块架构

```
Include/Timer/
└── Timer.h            # 全部声明（TimerWheel/TimerId/Stopwatch/Deadline）
src/Timer/
└── Timer.cpp          # TimerWheel 实现（Stopwatch/Deadline 为头文件内联）
```

| 组件 | 类型 | 职责 |
|------|------|------|
| `TimerWheel` | 类 | 定时器管理器：调度、触发、取消 |
| `TimerId` | 结构体 | 定时器句柄：cancel/isActive 的凭据 |
| `Stopwatch` | 类 | 计时工具：流逝时间测量 |
| `Deadline` | 类 | 超时判断：期限检查与剩余时间 |

命名空间：`LSX_LIB::Timer`。

---

## 构建与引入

### 通过 CMake（推荐）

以下两种方式**任选一种**。先在自己的工程目录新建 `main.cpp`，验证能否编译、链接并立即取消任务，不需要等待 60 秒：

```cpp
#include <Timer/Timer.h>

int main() {
    LSX_LIB::Timer::TimerWheel wheel;
    wheel.start();
    auto id = wheel.scheduleOnce(60000, [] {});
    return id.isValid() && wheel.cancel(id) ? 0 : 1;
}
```

**方式一：使用已经安装的 SDK。** 在 `main.cpp` 同目录创建 `CMakeLists.txt`：

```cmake
cmake_minimum_required(VERSION 3.15)
project(timer_demo LANGUAGES CXX)
find_package(lsx CONFIG REQUIRED)
add_executable(timer_demo main.cpp)
target_link_libraries(timer_demo PRIVATE lsx::static)
```

Linux 下将 `/path/to/sdk` 换成包含 `include/` 和 `lib/` 的安装前缀，不是源码目录：

```bash
cmake -S . -B build -DCMAKE_PREFIX_PATH=/path/to/sdk
cmake --build build
./build/timer_demo && echo OK
```

**方式二：直接使用源码。** 将 liblsx 源码放在自己工程的 `third_party/liblsx/`，改用下面的 `CMakeLists.txt`。在新的构建目录配置即可，不需要安装或设置 `CMAKE_PREFIX_PATH`。

```cmake
cmake_minimum_required(VERSION 3.15)
project(timer_demo LANGUAGES C CXX)
add_subdirectory(third_party/liblsx)
add_executable(timer_demo main.cpp)
target_link_libraries(timer_demo PRIVATE lsx::static)
```

在自己的工程目录运行：

```bash
cmake -S . -B build-src
cmake --build build-src --target timer_demo
./build-src/timer_demo && echo OK
```

两种方式运行成功均返回 0，终端显示 `OK`。示例默认选静态库（构建 liblsx 时 `TARGET_TYPE=both` 或 `static`）；若只构建了动态库（`shared`），将链接目标改成 `lsx::shared`。这两个目标都传递头文件路径、C++17 和线程依赖，不要在安装包中使用源码内部目标名 `lsx_static`。

### 手动集成

Timer 模块只需两个文件：`Include/Timer/Timer.h` 与 `src/Timer/Timer.cpp`。
不用上述库目标时，把 cpp 加入编译、`Include/` 加入头文件搜索路径并启用 C++17，另行链接线程库：

```cmake
find_package(Threads REQUIRED)
target_link_libraries(your_app PRIVATE Threads::Threads)
```

---

## TimerWheel 使用说明

### 生命周期

```cpp
LSX_LIB::Timer::TimerWheel timers;
timers.start();                      // 启动工作线程（幂等，重复调用无害）
// ... scheduleOnce / schedulePeriodic / cancel ...
timers.shutdown();                   // 停止线程并清空全部待触发定时器（幂等）
```

* start() 之后才能 schedule；shutdown 之后 schedule 返回**无效句柄**。
* 同一份已加载的 liblsx 为多个 `TimerWheel` 分配互不重复的句柄，可以将它们放在同一张 `std::unordered_map<TimerId, int, TimerIdHash>` 中。请记录所属实例：用 B 轮查询或取消 A 轮的句柄均返回 `false`，不会影响 B 轮的任务。
* `id.isValid()` 只表示数字非零；结束、取消或关闭不会修改你持有的副本。要检查是否还有待执行项，请在原实例存活时用 `isActive(id)`。不要假定编号从 1 开始、手动构造或保存后跨进程/独立库副本复用。
* 析构自动调用 shutdown——忘记 shutdown 也不会泄漏线程。
* shutdown 会**丢弃全部未触发的定时器**，需要"停机前跑完"的场景请自行等待。

### 一次性定时器

```cpp
#include "Timer/Timer.h"

LSX_LIB::Timer::TimerWheel timers;
timers.start();

auto id = timers.scheduleOnce(500, []() {          // 500ms 后触发一次
    std::cout << "timeout!" << std::endl;
});

// 触发前可取消
if (timers.cancel(id)) {
    std::cout << "取消成功" << std::endl;
}
// 触发后再 cancel 返回 false；isActive(id) 同步变 false
```

### 周期性定时器

```cpp
std::atomic<int> ticks{0};

auto id = timers.schedulePeriodic(100, [&ticks]() {   // 每 100ms 一次
    ++ticks;
});
// ... 运行期间每个间隔触发一次 ...
timers.cancel(id);                                     // 停止循环
```

周期语义：

* 间隔从**上次触发时刻**起算（非漂移对齐）。回调耗时长于间隔时，下一次
  会在回调结束后立即触发（不补触发错过的次数）。
* 回调里 cancel 自己：下一个间隔**不会**再触发（下一次到期在回调执行前
  已登记，取消后立即失效）。

### 回调内操作（全部安全）

```cpp
// 1. 回调内取消自己（防抖/单次重试场景常用）
// 需包含 <future> 和 <chrono>；timers 已启动，done() 由业务提供。
std::promise<LSX_LIB::Timer::TimerId> registered;
auto self = registered.get_future().share();
auto id = timers.schedulePeriodic(50, [&timers, self]() {
    if (self.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
    if (done()) timers.cancel(self.get());   // 取消下一次调度，不等待当前回调
});
registered.set_value(id); // 发布句柄，不能依靠 50 ms 延迟来保证同步
if (!id.isValid()) { /* 注册失败 */ }

// 2. 回调内调度新定时器（链式延迟）
timers.scheduleOnce(100, [&]() {
    timers.scheduleOnce(200, []() { /* 两段延迟 */ });
});

// 3. 回调内发布事件（与 EventBus 组合）
timers.scheduleOnce(1000, [&]() {
    bus.publish(SensorTimeout{id});
});
```

### 并发使用

所有公开方法线程安全，典型并发形态：

```cpp
// 线程 A：注册定时器
timers.scheduleOnce(1000, task_a);

// 线程 B：取消某个定时器
timers.cancel(id_from_a);

// 线程 C：查询
std::size_t n = timers.size();       // 当前待触发数量
bool live = timers.isActive(id);     // 某定时器是否待触发
```

### API 参考（TimerWheel）

| 方法 | 说明 | 返回 |
|------|------|------|
| `void start()` | 启动工作线程（幂等） | — |
| `void shutdown()` | 停止线程并清空待触发定时器（幂等） | — |
| `TimerId scheduleOnce(int64 delay_ms, Callback)` | 一次性定时器 | 句柄（失败/已 shutdown 返回无效） |
| `TimerId schedulePeriodic(int64 interval_ms, Callback)` | 周期定时器 | 句柄（同上） |
| `bool cancel(TimerId)` | 只取消待执行项；周期回调执行时仍可取消下一次 | 是否取消成功 |
| `bool isActive(TimerId)` | 是否待触发，不代表回调仍在执行或已经完成 | — |
| `size_t size()` | 待触发数量 | — |
| `bool isRunning()` | 是否仍在调度，false 不保证工作线程已退出 | — |

参数校验：负 delay、非正 interval、空回调均返回无效句柄，不会抛异常。

---

## Stopwatch 使用说明

基于 `std::chrono::steady_clock`（单调时钟，不受系统时间跳变影响）。

```cpp
LSX_LIB::Timer::Stopwatch sw;        // 构造即开始计时

auto ms = sw.elapsedMs();            // 已流逝毫秒（整数）
auto us = sw.elapsedUs();            // 已流逝微秒（整数）
auto s  = sw.elapsedSeconds();       // 已流逝秒（浮点，double）

sw.restart();                        // 重新从现在开始计时
```

典型用途：测量一段代码的耗时、限流窗口、重试间隔。

```cpp
LSX_LIB::Timer::Stopwatch sw;
do_expensive_work();
std::cout << "耗时 " << sw.elapsedMs() << "ms" << std::endl;
```

---

## Deadline 使用说明

以构造时刻为起点的超时判断，常用于循环里检查"还有没有时间"。

```cpp
LSX_LIB::Timer::Deadline d(5000);    // 5 秒期限

while (!d.expired()) {
    if (!process_one_item()) break;
}
// remainingMs() 返回剩余毫秒（超时后为 0）
```

**永不超时语义**：timeout_ms <= 0（含 0 和负数）表示永不超时——

* expired() 恒为 false
* remainingMs() 恒为 -1

适合"可配置超时，0 表示不限"的接口约定。

---

## 与 Scheduler 的选型对比

| 维度 | TimerWheel（本模块） | Scheduler（Thread 模块） |
|------|---------------------|--------------------------|
| 线程占用 | **1 个工作线程**服务全部定时器 | 每个任务一个线程 |
| 定时器规模 | 成百上千无压力 | 十几个即有明显开销 |
| 精度 | 毫秒级，统一排序调度 | 毫秒级，独立线程独立计时 |
| 回调阻塞影响 | 阻塞同轮其它定时器 | 只影响自己的线程 |
| 暂停/恢复 | 不支持 | 支持（ThreadWrapper 提供） |
| 适用场景 | 大量短回调定时（心跳、轮询、防抖） | 少量长任务、需要生命周期控制 |

**经验法则**：默认用 TimerWheel；只有回调必须长时间阻塞（如阻塞式 IO 循环）
或需要暂停/恢复时才用 Scheduler。

---

## 常见错误用法与规避

### 1. 回调里做阻塞操作

```cpp
// 错误：阻塞回调会拖延同轮其它定时器
timers.schedulePeriodic(100, []() {
    auto data = blocking_recv();   // 可能阻塞数秒
    process(data);
});

// 正确：回调只投递，重活交给线程池
timers.schedulePeriodic(100, [&pool]() {
    pool.enqueue([]() { blocking_recv_and_process(); });
});
```

### 2. 用 getState() == STOPPED 判断任务退出

参见 Thread 模块文档的同名章节——定时器回调内如果操作 ThreadWrapper，
退出条件请用 isStopRequested()。

### 3. 期望 shutdown 后回调再触发

shutdown 清空全部待触发定时器。需要"关闭前完成最后一次"的逻辑请在
shutdown 前用回调末尾的事件或 promise 等待业务完成。一次性任务在调用前就从待执行队列移除，不能轮询 isActive 代替完成信号。释放回调引用的资源前，先由外部线程调用 shutdown 并等它返回。

### 4. 在回调里同步等待另一个定时器

两个定时器共用一个工作线程，互相等待会死锁。跨定时器等待请用
EventBus + 线程池，或把逻辑合并进一个回调。
