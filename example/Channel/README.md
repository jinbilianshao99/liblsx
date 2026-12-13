# Channel 线程间消息通道

`LSX_LIB::Channel::Channel<T>` 是有界 FIFO，适合把采集、解析、写盘等步骤安排到不同线程。每条消息由一个消费者取走。容量按消息数计算，发送速度超过处理速度时，容量限制会让生产者等待或按应用规则处理失败。

## 第一次运行

在 liblsx 根目录执行以下命令。第一项运行生产者和消费者示例，第二项验证容量、时限和并发等边界。

```bash
cmake -S . -B build/examples -DBUILD_EXAMPLES=ON
cmake --build build/examples --target example_channel lsx_tests
(cd build/examples && ctest --output-on-failure -R '^example_channel$')
./build/examples/x86/bin/lsx_tests test_channel.cpp
```

[生产者和消费者源码](../../examples/example_channel.cpp)

## 创建、发送和结束

包含 `Channel/lsx_channel.h`。构造时指定大于零的容量。消息类型必须能无异常地移动构造，例如整数、许多常用标准容器或 `std::unique_ptr`。通道拥有成功入队的消息。阻塞等待期间，调用方应保持发送参数有效。

```cpp
#include "Channel/lsx_channel.h"
using Mailbox = LSX_LIB::Channel::Channel<int>;

int main() {
    Mailbox mailbox(1);

    const auto sent = mailbox.trySend(42);
    if (sent.isErr()) {
        // 根据 sent.error() 决定重试或退出。
        return 1;
}
mailbox.close(); // 关闭后仍可读取已入队的 42。
const auto first = mailbox.receive();
if (first.isErr() || first.value() != 42) return 1;
const auto end = mailbox.receive();
return end.isErr() && end.error() == Mailbox::Error::Closed ? 0 : 1;
}
```

多生产者场景中，协调线程应在所有生产者完成后调用 `close()`。关闭会唤醒所有等待者。消费者循环读取到 `Closed`，主线程 join 所有访问通道的线程后再销毁对象。

## 怎样选择等待方式

| 方法 | 满或空时 | 通道关闭后 |
|---|---|---|
| `send(value)` / `receive()` | 等到有空位或有消息 | 发送返回 `Closed`，消费完后接收返回 `Closed` |
| `trySend(value)` / `tryReceive()` | 返回 `WouldBlock` | 同上 |
| `sendUntil(deadline, value)` / `receiveUntil(deadline)` | 到期仍不可操作则返回 `Timeout` | 同上 |

截止时间来自 `Mailbox::Clock`，也就是 `std::chrono::steady_clock`。例如 `Mailbox::Clock::now() + std::chrono::milliseconds(250)`。即使已到期，只要当前可以完成，方法也可以立即成功。返回 `WouldBlock`、`Timeout` 或 `Closed` 的发送没有取走原对象。元素的构造、移动和析构可能在持锁时执行，元素操作不得重新调用同一个通道。

**这些函数不是硬实时接口。** `try` 不等消息或空位，但仍要获取内部互斥锁。`Until` 的期限限制的是条件等待，不是整个调用的耗时；锁竞争、元素操作和线程调度都可能延后返回。大帧建议在锁外准备好，再以 `std::unique_ptr` 移入通道。`WouldBlock`、`Timeout`、`Closed` 会保留原消息，用户自定义构造函数抛出异常则不能保证原参数未发生变化。

**异常时也要收尾。** 示例用作用域对象在生产者正常退出或抛异常时先关闭通道、再等待线程结束。消费者内部捕获异常并关闭通道，通知仍在等待空位的发送者；主线程在 join 之后才读取异常信息。调用 `close()` 本身不等于工作线程已经退出。

## 如何解读验证结果

运行示例时应按顺序看到帧 1 至 5。专项用例验证零容量失败、满或空时的结果、移动独占消息、等待线程被唤醒、多个生产者和消费者收发，以及元素构造失败后容量仍然可用。

可用 `timeout 30s ./build/examples/x86/bin/lsx_tests test_channel.cpp` 在 Linux 上给整组阻塞测试设定独立的进程时限。多生产者用例检查每个来源的 FIFO 顺序，不假定不同生产者之间的顺序或唤醒公平性。
