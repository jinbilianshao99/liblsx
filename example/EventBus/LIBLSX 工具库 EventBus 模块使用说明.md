# LIBLSX 工具库 EventBus 模块使用说明

## 先跑一个可验证的例子

**要做的事：解耦设备状态更新与界面或日志。** 定义事件类型，创建总线并保存订阅句柄，再发布事件；需要结束时先取消订阅，最后释放回调依赖的对象。

从项目根目录执行（先按[入门步骤](../README.md)配置 `build/check`；多配置生成器加 `--config Release` 和 `-C Release`）：

```sh
cmake --build build/check --target example_eventbus lsx_tests --parallel 2
(cd build/check && ctest -V -R '^example_eventbus$')
```

- **成功时：**看到“EventBus 发布、转发、计数与退订验证通过”。
- **常见问题：**回调运行在发布线程，耗时工作应转交线程池。总线与回调捕获对象的生命周期必须覆盖正在进行的发布。
- **跟着源码读：**[可执行演示](../../examples/example_eventbus.cpp) · [模块断言](../../examples/test_eventbus.cpp)。在 Linux x86 单配置构建中可运行 `./build/check/x86/bin/lsx_tests test_eventbus.cpp`；其他目标路径见[平台说明](../Platforms/README.md)。


### 订阅句柄决定回调的生命周期

1. 为需要区分的事件定义结构体，例如 `struct SensorData { int value; };`。
2. 用 `auto subscription = bus.subscribe<SensorData>(handler);` 保存句柄。
3. 调用 `bus.publish(SensorData{42})`。本次发布在当前线程完成回调。
4. 用 `subscription.unsubscribe()` 停止接受新分发，或在句柄作用域结束时自动退订。

复制句柄会共享同一次订阅，任一副本析构也会让其余副本失效。移动句柄会转移订阅。多个线程发布时，同一回调可能并发执行，捕获的共享数据应使用互斥锁或原子变量。发布使用订阅快照，回调中可以再次发布或退订。示例验证嵌套转发、自退订、作用域退订和订阅计数。


---

## 目录

1. [模块概述](#模块概述)
2. [模块架构](#模块架构)
3. [核心概念](#核心概念)
4. [快速上手](#快速上手)
5. [EventBus API 参考](#eventbus-api-参考)
6. [Subscription 句柄语义](#subscription-句柄语义)
7. [线程模型与并发](#线程模型与并发)
8. [与其它模块的组合模式](#与其它模块的组合模式)
9. [常见错误用法与规避](#常见错误用法与规避)

---

## 模块概述

EventBus 提供类型安全的发布-订阅（pub/sub）机制，用于模块间解耦：发布者不需要
知道谁在消费，订阅者按事件类型注册处理回调。

核心特性：

* **类型即路由键**：事件类型（任意可拷贝 C++ 类型）决定分发目标，编译期类型安全。
* **RAII 订阅句柄**：Subscription 析构自动退订，不等待在途回调。
* **回调内安全**：回调中可嵌套 publish、subscribe、unsubscribe（含退订自己）。
* **线程安全**：publish/subscribe/unsubscribe 均可多线程并发调用。
* **header-only**：整个模块只有一个头文件，直接 include 即可使用。

---

## 模块架构

```
Include/EventBus/
├── EventBus.h         # EventBus + Subscription 全部实现（header-only）
└── lsx_eventbus.h     # 便利头文件（等价于 include EventBus.h）
```

命名空间：`LSX_LIB::EventBus`。

---

## 核心概念

### 事件类型

任意**可拷贝**的 C++ 类型都可作为事件。推荐为每类事件定义专门的结构体：

```cpp
struct SensorData   { int id; double value; };
struct ConfigChanged{ std::string key; };
struct ShutdownRequested {};
```

事件类型本身即路由键——subscribe<T> 与 publish(T) 按编译期类型精确匹配，
不同类型的事件互不干扰，无需字符串约定或枚举注册。
回调收到本次发布对象的常量引用，即使事件类型重载或禁用了取址运算符 `operator&` 也一样。
若要异步处理，请在回调返回前复制所需数据，不要保存可能失效的引用。

### 订阅句柄（Subscription）

subscribe 返回一个 Subscription 句柄，它是退订的唯一凭据：

* **RAII**：句柄析构自动退订，不会等待已通过检查的调用
* **手动退订**：sub.unsubscribe()，幂等，可随时调用
* **拷贝共享**：拷贝出的句柄与原句柄共享退订标志，任意一份退订全部失效
* **移动接续**：移动后的新句柄接管原订阅
* **isValid()**：查询是否仍有效（未退订且总线存活）

---

## 快速上手

将下面的完整代码保存为项目根目录下的 `sensor.cpp`。EventBus 只需要头文件，无需单独链接 liblsx。

```cpp
#include "EventBus/EventBus.h"
#include <iostream>

// 1. 定义事件类型（struct 字段即事件数据）
struct SensorData { int id; double value; };

int main() {
    LSX_LIB::EventBus::EventBus bus;

    // 2. 订阅并保存句柄
    auto sub = bus.subscribe<SensorData>([](const SensorData& e) {
        std::cout << "传感器 " << e.id << " 数值 " << e.value << '\n';
    });

    // 3. 发布：在调用者线程同步分发给全部订阅者
    bus.publish(SensorData{1, 3.14});

    // 4. 手动退订；若省略此行，sub 离开作用域时也会自动退订
    sub.unsubscribe();
    bus.publish(SensorData{2, 5.0});  // 不再输出
}
```

在 Linux 上运行以下命令，应只看到一行 `传感器 1 数值 3.14`：

```bash
c++ -std=c++17 -pthread -IInclude sensor.cpp -o sensor
./sensor
```

---

## EventBus API 参考

| 方法 | 说明 |
|------|------|
| `template<class T> Subscription subscribe(std::function<void(const T&)>)` | 订阅 T 类型事件，返回句柄；空处理器返回无效句柄 |
| `template<class T> void publish(const T& event)` | 依次分发；某回调抛出异常时终止本次分发并向上传播 |
| `template<class T> size_t subscriberCount()` | 当前 T 类型的订阅者数量 |

无订阅者时 publish 是安全的空操作，不会分配或报错。

---

## Subscription 句柄语义

下面是另一个可以单独运行的程序。先移动有效句柄，再复制它，最后通过副本退订。
复制句柄不会重复注册回调，所以只有第一次发布会输出一行 `点击 1`。

```cpp
#include "EventBus/EventBus.h"
#include <cassert>
#include <iostream>
#include <utility>

struct EvClick { int id; };

int main() {
    LSX_LIB::EventBus::EventBus bus;
    auto sub = bus.subscribe<EvClick>([](const EvClick& e) {
        std::cout << "点击 " << e.id << '\n';
    });
    auto moved = std::move(sub);
    assert(!sub.isValid() && moved.isValid());

    auto copy = moved;
    assert(copy.isValid() && bus.subscriberCount<EvClick>() == 1);
    bus.publish(EvClick{1});

    copy.unsubscribe();  // moved 也随之失效
    assert(!copy.isValid() && !moved.isValid());
    moved.unsubscribe(); // 重复退订是安全的
    bus.publish(EvClick{2});
}
```

在 Linux 项目根目录运行 `sh tests/check_eventbus_docs.sh`，可以直接从本文提取上述两个完整示例，分别编译并核对输出。

**总线销毁保护**：EventBus 析构会使全部句柄自动失效。之后对句柄调用
unsubscribe/isValid 均安全（不会回访已销毁的总线）——这是测试覆盖过的边界。

---

## 线程模型与并发

### 分发语义

publish 在**调用者线程**分发给本次快照内尚未取消的订阅者——回调与 publish 调用方
在同一线程执行。这带来两个推论：

* 只在同一个线程发布时，同一回调不会被多个发布线程同时调用。多个发布线程需要同步回调访问的共享数据。
* publish 的耗时 = 全部订阅回调耗时之和，重回调会拖慢发布方

发布时取得同类型共享快照。订阅关系发生改变后，下次发布才重建列表；正在分发的快照不接收新订阅。每次调用前检查退订标志。**退订不会等待已通过检查的回调**，它们甚至可能在退订返回后才进入。应优先用按值捕获或在回调中将 weak_ptr 提升为临时强引用；若捕获裸引用，需先停止并回收发布线程，再释放对象。

同一句柄初始化后，允许多个线程共同调用 `isValid()` 和 `unsubscribe()`。赋值、移动及析构期间不能再并发访问该句柄。自退订要在句柄赋值完成后才允许其他线程发布。总线本身也不能与正在使用它的线程并发析构。

### 多线程并发发布

多个线程同时 publish 是安全的，回调会分别在各发布线程中执行：

```cpp
// 4 个线程并发发布，订阅者累计收到全部事件（每线程独立串行）
std::vector<std::thread> publishers;
for (int t = 0; t < 4; ++t) {
    publishers.emplace_back([&bus]() {
        for (int i = 0; i < 100; ++i) bus.publish(EvData{"ab"});
    });
}
for (auto& worker : publishers) worker.join();
```

### 需要异步分发时

EventBus 本身不提供异步队列，推荐与 ThreadPool 组合——订阅回调只做投递：

```cpp
auto queued = bus.subscribe<SensorData>([&pool](const SensorData& e) {
    pool.enqueue([e]() { heavy_process(e); });   // 按值捕获，投递到线程池
});
```

---

## 与其它模块的组合模式

### EventBus + TimerWheel：防抖 / 延迟响应

```cpp
// 配置高频变更时，停止变更 100ms 后才真正重载（防抖）
// timers 已启动。每次订阅持有自己的状态，不在不同订阅间共用静态变量。
struct Debounce {
    std::mutex mutex;
    LSX_LIB::Timer::TimerId pending{};
};
auto state = std::make_shared<Debounce>();
auto reload = bus.subscribe<ConfigChanged>([state, &timers](const ConfigChanged&) {
    std::lock_guard<std::mutex> lock(state->mutex);
    timers.cancel(state->pending); // 不会撤销已开始的任务
    state->pending = timers.scheduleOnce(100, []() { reload_config(); });
});
```

以上展示取消尚未分发的任务。若计时轮尚未启动或已关闭，应检查 `state->pending.isValid()`（在锁内检查）并按业务策略处理失败。退出前停发并回收发布线程，退订、取消剩余任务后再关闭定时器。线程池与日志示例也要让被捕获对象活到最后一次回调结束。

### EventBus + ThreadPool：异步事件处理

```cpp
// 事件投递线程池，发布方不被重回调阻塞
auto frames = bus.subscribe<FrameArrived>([&pool](const FrameArrived& f) {
    pool.enqueue([f]() { decode_and_render(f); });
});
```

### EventBus + Logger：事件审计

```cpp
// 统一事件日志切面：所有事件类型都可包一层记录
auto audit = bus.subscribe<SensorData>([&logger](const SensorData& e) {
    LSX_LOG_INFO(logger, "sensor " + std::to_string(e.id) + " = " + std::to_string(e.value));
});
```

---

## 常见错误用法与规避

### 1. 在订阅回调里做阻塞操作

```cpp
// 会阻塞发布方线程（同步分发）——重活请投递线程池（见上文组合模式）
auto blocking = bus.subscribe<FrameArrived>([](const FrameArrived& f) {
    blocking_decode(f);   // 阻塞数秒，发布方跟着卡住
});
```

### 2. 用字符串或裸 int 做事件类型

```cpp
// 类型不承载语义，subscribe<int> 会接收所有 int 事件
bus.publish(42);

// 正确：为每类事件定义 struct
struct TemperatureAlert { int sensor_id; double value; };
```

### 3. 忘记保存 subscribe 返回的句柄

```cpp
// 错误：句柄立即析构 → 订阅立即退订 → 回调永远不会被调用
bus.subscribe<EvClick>(handler);

// 正确：保存句柄，按需管理生命周期
auto sub = bus.subscribe<EvClick>(handler);
```

### 4. 在总线销毁后仍期待回调触发

EventBus 析构后所有订阅失效且不再触发任何回调。生命周期上应保证
总线比全部订阅者活得久（成员声明顺序、单例析构顺序需留意）。
