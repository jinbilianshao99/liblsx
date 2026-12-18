# LIBLSX 工具库 Memory 模块使用说明

## 先跑一个可验证的例子

**要做的事：选择字节缓存、消息队列或共享内存。** 固定偏移用 Buffer；顺序字节流用 Pipe 或 ByteRing；固定记录用 FixedSizeQueue。共享段由一个所有者创建，其他对象打开、读写后先分离，所有者最后销毁。

从项目根目录执行（先按[入门步骤](../README.md)配置 `build/check`；多配置生成器加 `--config Release` 和 `-C Release`）：

```sh
cmake --build build/check --target example_memory lsx_tests --parallel 2
(cd build/check && ctest -V -R '^example_memory$')
```

- **成功时：**看到“缓冲区、字节流、消息队列、固定块和共享内存验证通过”。
- **常见问题：**Buffer 的读写允许短操作，须检查实际长度。POSIX 共享内存键使用已存在的临时文件；Windows 用命名映射并在 Open 时传实际容量。
- **跟着源码读：**[可执行演示](../../examples/example_memory.cpp) · [模块断言](../../examples/test_memory.cpp)。在 Linux x86 单配置构建中可运行 `./build/check/x86/bin/lsx_tests test_memory.cpp`；其他目标路径见[平台说明](../Platforms/README.md)。

另见 [无堆分配接收与字节序实战](../Embedded/README.md) 和 [回绕、边界与字节序测试](../../examples/test_embedded.cpp)。

### 按数据形状选择组件

| 数据和场景 | 组件 | 第一个练习 |
|---|---|---|
| 固定内存接收串口半包 | `ByteRing<N>` | [检查长度后整块读取](../Embedded/README.md) |
| 在已知偏移读取或更新几字节 | `Buffer` | `Fill → WriteAt → ReadAt → Resize`，检查实际读写长度 |
| 分批传输不等长字节流 | `Pipe` | 先写三个字节，再分两次读出，确认读取会消耗数据 |
| 保存 C++ 元素，按队首顺序取出 | `FIFO<T>`、`Queue<T>`、`CircularQueue<T>` | 先读空队列，再测试 FIFO、队满和循环回绕 |
| 每条记录恰好占固定字节数 | `FixedSizeQueue`、`CircularFixedSizeQueue`、`FixedSizePipe` | 验证错长度、满、窥视、阻塞超时；两类固定队列均拒绝满队列写入 |
| 将一段字节共享给其他进程 | `SharedMemory` | 创建者 `Create`，使用者 `Open`，读写偏移一致，最后 `Detach/Destroy` |

`Queue<T>` 与 `FIFO<T>` 的 `Clear()` 先在锁内交换容器，再在锁外释放旧元素。其他持锁操作中的元素复制、移动和析构不得重入同一队列。并发使用 `Queue<T>` 或 `FIFO<T>` 时选择 `PeekCopy()`，它会在锁内复制队首。使用原有的引用式 `Peek()` 时，调用方应保证引用使用期间队列不会被修改。

入口是 `MemoryManagement/lsx_memory.h`，也可以单独包含组件头。Linux `SharedMemory` 使用 System V 共享内存，作为键的路径必须先存在。对象锁只协调同一对象内部访问，跨对象或跨进程的数据协议需要额外同步。要在线程间传递带所有权的对象，并在关闭时排空队列，使用 [Channel](../Channel/README.md)。

仅 Linux 的聚合头包含以下两个设备接口。`BRAMMapper` 通过 `/dev/mem` 访问板卡映射区，`RegisterAccess` 调用平台的 `devmem`。命令启动、执行、退出或读值解析失败会抛出 `std::runtime_error`，即使工具有输出也要正常退出才算成功。它们需要设备权限和厂商给出的地址范围。普通示例只验证软件容器与共享内存。真机验证请使用板卡资料明确标注为可读写的测试寄存器，根据寄存器宽度在授权测试台记录写入与读回结果。


## 概述

`LSX_LIB::Memory` 是一个 C++ 工具库，提供了一系列用于内存管理和数据结构实现的模块。这些模块包括先进先出 (FIFO) 队列、管道 (Pipe)、循环队列 (CircularQueue)、通用队列 (Queue)、共享内存 (SharedMemory) 以及内存缓冲区 (Buffer)。为了满足现代多线程应用程序的需求，所有模块都设计为线程安全的，并提供了一致的接口和管理功能。

库的主要特点：

* **模块化设计:** 每个功能都由一个独立的类实现。
* **面向对象:** 封装了数据和操作。
* **命名空间:** 所有组件都位于 `LSX_LIB::Memory` 命名空间下。
* **线程安全:** 通过内部使用 `std::mutex` 和 `std::condition_variable` 保证在多线程环境下的安全访问。
* **灵活的队列/管道:** 提供处理任意数据类型 (`template<T>`) 的队列和处理字节流的管道。
* **固定大小块管理:** 提供专门用于高效管理固定大小内存块的队列和管道模块。
* **共享内存:** 提供了跨进程共享内存的基本管理功能。
* **内存缓冲区:** 提供了动态大小的内存块管理功能。

## 命名空间

库中的所有类和函数都位于 `LSX_LIB::Memory` 命名空间下。在使用时，您可以通过以下方式引用：

```cpp
LSX_LIB::Memory::Buffer myBuffer;
```

或者，在函数或源文件顶部使用 `using namespace` 简化：

```cpp
using namespace LSX_LIB::Memory;
Buffer myBuffer;
```

## 通用接口约定

为了保持一致性，许多模块采用了类似的接口命名约定：

* **管理函数:** `Clear()`, `Resize()`, `Create()`, `Open()`, `Detach()`, `Destroy()`, `Fill()`.
* **数据存取函数:**

偏移越界返回 0 或空向量；起点合法但跨过末尾时，只处理剩余部分。例：4 字节缓冲从偏移 2 写入 3 字节，返回 2。使用 `GetData()` 得到的区间可在同一缓冲内重叠搬移，但指针有效期和并发同步由调用者负责。 `Put()` (写入/入队), `Get()` (读取/出队), `Peek()` (查看但不移除), `WriteAt()`, `ReadAt()`, `Write()`, `Read()`.
    * 队列类常用 `Put`/`Get` 作为 `Push`/`Pop` 的别名或主名称。
    * 管道类常用 `Write`/`Read` 作为数据流存取的主名称。
    * 缓冲区和共享内存使用 `WriteAt`/`ReadAt` 或 `Write`/`Read` 进行带偏移量的直接内存存取。
* **状态函数:** `Is...()` (例如 `IsEmpty()`, `IsFull()`, `IsAttached()`, `IsOwner()`), `Size()`, `Capacity()`, `BlockSize()`, `BlockCount()`, `TotalSize()`, `GetAddress()`, `GetData()`.

某些方法（如 `Get()`, `Pop()`, `Read()`）在操作失败（如队列空、管道空）时可能返回 `std::optional` 或 `bool` 并通过参数拷贝数据，这取决于具体的模块设计。需要抛出异常的情况（如 FIFO 或 Queue 的引用式 `Peek()` 空队列，构造函数参数无效）会使用标准 C++ 异常。

## 线程安全说明

库中的每个模块都设计为线程安全的。这意味着您可以从多个线程并发地调用同一个对象的公共方法，而无需额外的外部锁定。

* **内部同步:** 每个类内部都有一个 `mutable std::mutex mutex_` 成员，用于保护其共享的可变状态（如队列的头尾指针、大小、底层数据结构）。所有公共方法在访问或修改这些状态前都会锁定此互斥量，并在方法结束时自动解锁（通过 `std::lock_guard` 或 `std::unique_lock`）。
* **条件变量:** 对于支持阻塞操作的模块（如 `FixedSizeQueue`, `CircularFixedSizeQueue`, `FixedSizePipe`, `Pipe` 的阻塞读写），使用了 `std::condition_variable` 来实现线程间的等待和通知机制。
* **SharedMemory 注意事项:** `SharedMemory` 类保证了对共享内存段 *句柄和地址* 的获取以及通过其 `Write`/`Read` 方法进行的数据复制是线程安全的。但是，如果您获取 SharedMemory 的裸指针 (`GetAddress()`) 并在多个线程中直接读写该内存区域 *内部* 的复杂数据结构（例如，您在共享内存中实现了一个自定义链表），那么您需要自己负责在该共享内存区域内实现额外的同步机制（例如，在共享内存段中放置互斥量或使用原子操作），以保护该数据结构的完整性。`SharedMemory` 类本身不提供这种内部数据结构的同步。

## 模块详细说明

### 1. FIFO 模块 (`FIFO<T>`)

实现一个通用的先进先出 (FIFO) 队列，可以存储任意类型 `T` 的数据。底层使用 `std::queue`。

* **用途:** 需要按顺序处理元素的通用场景。
* **特点:** 无界（容量受系统内存限制），线程安全。

**类定义:**

```cpp
template<typename T>
class FIFO { ... };
```

**构造函数:**

```cpp
FIFO(); // 创建一个空的 FIFO 队列
```

**管理函数:**

* `void Clear();` : 清空队列中的所有元素。

**数据存取函数:**

* `void Push(const T& value);` : 将元素添加到队列尾部。
* `void Put(const T& value);` : `Push` 的别名。
* `std::optional<T> Pop();` : 移除并返回队列头部的元素。如果队列为空，返回 `std::nullopt`。
* `std::optional<T> Get();` : `Pop` 的别名。
* `const T& Peek() const;` : 返回队列头部的元素，但不移除。如果队列为空，抛出 `std::out_of_range` 异常。

**状态函数:**

* `bool IsEmpty() const;` : 检查队列是否为空。
* `size_t Size() const;` : 返回队列中元素的数量。

**示例:**

```cpp
FIFO<std::string> string_fifo;
string_fifo.Put("Hello");
string_fifo.Put("World");
if (auto str = string_fifo.Get()) {
    std::cout << "FIFO: " << *str << std::endl; // 输出 Hello
}
std::cout << "FIFO size: " << string_fifo.Size() << std::endl; // 输出 1
string_fifo.Clear();
```

### 2. Pipe 模块 (`Pipe`)

实现一个通用的字节流管道，适用于传输可变长度的字节数据。底层使用 `std::deque<uint8_t>`。

* **用途:** 处理字节流，如网络通信、文件读写缓冲等。
* **特点:** 线程安全，支持非阻塞和阻塞读写。默认是无界（容量受系统内存限制）。

**类定义:**

```cpp
class Pipe { ... };
```

**构造函数:**

```cpp
Pipe(); // 创建一个空的管道
```

**管理函数:**

* `void Clear();` : 清空管道中的所有字节。

**数据存取函数 (非阻塞):**

* `size_t Write(const uint8_t* data, size_t size);` : 写入指定数量的字节到管道。返回实际写入的字节数（对于当前无界实现，通常等于 `size`）。
* `size_t Write(const std::vector<uint8_t>& data);` : 写入 `std::vector<uint8_t>` 到管道。
* `size_t Put(const uint8_t* data, size_t size);` : `Write` 的别名。
* `size_t Put(const std::vector<uint8_t>& data);` : `Write` 的别名。
* `size_t Read(uint8_t* buffer, size_t size);` : 从管道读取最多指定数量的字节到缓冲区。返回实际读取的字节数（可能小于 `size`，如果管道数据不足或为空）。
* `std::vector<uint8_t> Read(size_t size);` : 从管道读取最多指定数量的字节，返回 `std::vector<uint8_t>`。
* `size_t Get(uint8_t* buffer, size_t size);` : `Read` 的别名。
* `std::vector<uint8_t> Get(size_t size);` : `Read` 的别名。
* `size_t Peek(uint8_t* buffer, size_t size) const;` : 查看（但不移除）管道头部的字节。返回实际查看的字节数。
* `std::vector<uint8_t> Peek(size_t size) const;` : 查看管道头部的字节，返回 `std::vector<uint8_t>`。

**数据存取函数 (阻塞):**

* `size_t ReadBlocking(uint8_t* buffer, size_t size, long timeout_ms = -1);` : 阻塞读取字节。
    * `timeout_ms < 0`: 无限等待直到有数据可读。
    * `timeout_ms == 0`: 非阻塞（行为同 `Read`）。
    * `timeout_ms > 0`: 最多等待指定毫秒。
    * 返回实际读取的字节数，超时返回 0。
* `std::vector<uint8_t> ReadBlocking(size_t size, long timeout_ms = -1);` : 阻塞读取字节，返回 `std::vector<uint8_t>`。
* `size_t WriteBlocking(const uint8_t* data, size_t size, long timeout_ms = -1);` : 阻塞写入字节。对于无界管道，行为同 `Write`。对于潜在的有界管道实现，可能会等待直到有足够空间。返回实际写入字节数，超时返回 0。
* `size_t WriteBlocking(const std::vector<uint8_t>& data, long timeout_ms = -1);` : 阻塞写入字节，接收 `std::vector<uint8_t>`。

**状态函数:**

* `bool IsEmpty() const;` : 检查管道是否为空。
* `size_t Size() const;` : 返回管道中当前字节的数量。

**示例:**

```cpp
Pipe byte_pipe;
std::vector<uint8_t> send = { 'a', 'b', 'c' };
byte_pipe.Write(send);
std::vector<uint8_t> received = byte_pipe.Read(5); // Reads max 5 bytes
std::cout << "Pipe read " << received.size() << " bytes." << std::endl;
std::vector<uint8_t> peeked = byte_pipe.Peek(1);
std::cout << "Pipe peeked " << peeked.size() << " byte." << std::endl;
```

### 3. CircularQueue 模块

> **v0.1.2 修复**：此前 Enqueue/Dequeue 内部持锁调用 IsFull/IsEmpty 造成
> std::mutex 重入死锁，首次入队即阻塞。现已通过内部不加锁检查修复，
> 下方接口签名与行为描述均以修复后为准。 (`CircularQueue<T>`)

实现一个通用的循环队列，按先进先出顺序保存元素。容量固定的是元素个数，不是总字节数。

* **用途:** 需要限定排队数量的缓冲场景。普通整数等直接放在预分配槽位里；带非平凡析构的对象每次入队会分配一个独立节点。
* **特点:** 有界，固定容量，线程安全。

**类定义:**

```cpp
template<typename T>
class CircularQueue { ... };
```

**构造函数:**

```cpp
CircularQueue(size_t usable_capacity); // 创建指定可用容量的循环队列。usable_capacity >= 1。
```

**管理函数:**

* `void Clear();` : 移除全部元素，解锁后释放旧节点。并发写入的新元素不会被旧节点的清理移除。不会保证将内存字节清零。

**数据存取函数:**

* `bool Enqueue(const T& value);` : 将元素添加到队列尾部。如果队列已满，返回 `false`。
* `bool Put(const T& value);` : `Enqueue` 的别名。
* `std::optional<T> Dequeue();` : 移除并返回队列头部的元素。如果队列为空，返回 `std::nullopt`。
* `std::optional<T> Get();` : `Dequeue` 的别名。
* `std::optional<T> Peek() const;` : 返回队首元素的副本，不移除；为空时返回 `std::nullopt`。

例如，队列保存带 `std::shared_ptr` 的可复制事件时，`Get()` 成功后原槽位不再持有该引用，返回值仍持有它。元素复制时不要重入同一队列。内存分配或复制构造可能抛异常；返回值构造失败不会提交出队。清空独立节点需要临时指针数组，分配失败则队列不变。升级后请用新头文件重编所有使用此模板的代码。

**状态函数:**

* `bool IsEmpty() const;` : 检查队列是否为空。
* `bool IsFull() const;` : 检查队列是否已满。
* `size_t Size() const;` : 返回队列中当前元素的数量。
* `size_t Capacity() const;` : 返回队列的最大可用容量。

**示例:**

```cpp
CircularQueue<int> int_cqueue(5); // 容量为 5
int_cqueue.Put(1);
int_cqueue.Put(2);
if (int_cqueue.Put(3)) std::cout << "Enqueued 3" << std::endl;
std::cout << "CQueue size: " << int_cqueue.Size() << ", full: " << int_cqueue.IsFull() << std::endl;
if (auto val = int_cqueue.Get()) {
    std::cout << "Dequeued: " << *val << std::endl; // 输出 1
}
```

### 4. Queue 模块 (`Queue<T>`)

实现一个通用的队列功能，类似于 `FIFO`，但保留了 `std::deque` 的通用命名。

* **用途:** 与 `FIFO` 类似，通用队列处理场景。
* **特点:** 无界（容量受系统内存限制），线程安全。

**类定义:**

```cpp
template<typename T>
class Queue { ... };
```

**构造函数:**

```cpp
Queue(); // 创建一个空的队列
```

**管理函数:**

* `void Clear();` : 清空队列。

**数据存取函数:**

* `void Push(const T& value);` : 将元素添加到队列尾部。
* `void Put(const T& value);` : `Push` 的别名。
* `std::optional<T> Pop();` : 移除并返回队列头部的元素。如果队列为空，返回 `std::nullopt`。
* `std::optional<T> Get();` : `Pop` 的别名。
* `const T& Peek() const;` : 返回队列头部的元素，但不移除。如果队列为空，抛出 `std::out_of_range` 异常。

**状态函数:**

* `bool IsEmpty() const;` : 检查队列是否为空。
* `size_t Size() const;` : 返回队列中元素的数量。

**示例:**

```cpp
Queue<double> double_queue;
double_queue.Put(3.14);
double_queue.Put(2.71);
if (auto val = double_queue.Get()) {
    std::cout << "Queue: " << *val << std::endl; // 输出 3.14
}
```

### 5. SharedMemory 模块 (`SharedMemory`)

实现进程间共享内存的基本管理功能。

* **用途:** 在同一台机器上的不同进程之间高效地共享数据。
* **特点:** OS 依赖，线程安全（针对对象的管理操作和直接读写方法）。

**类定义:**

```cpp
class SharedMemory { ... };
```

**构造函数:**

```cpp
SharedMemory(); // 创建一个 SharedMemory 对象实例
```

**管理函数:**

* `bool Create(const std::string& key_or_name, size_t size);` : 创建并附加到一个新的共享内存段。如果已存在同名段，通常会失败（取决于 OS 实现和标志）。`key_or_name` 用于标识共享内存段（在 POSIX 系统上通常是用于 `ftok` 的文件路径，在 Windows 上是对象名称）。`size` 为段的大小（字节）。成功返回 `true`。
* `bool Open(const std::string& key_or_name, size_t size);` : 附加到已存在的共享内存段。`size` 用于指定映射视图的大小（通常等于或小于实际段大小）。成功返回 `true`。
* `bool TryDetach();` : 解除本地映射并在 Windows 关闭本地句柄。全部成功或已完成返回 `true`。失败可重试，只重试尚未完成的步骤；不能仅凭 `IsAttached() == false` 推断句柄已关闭。
* `void Detach();` : 兼容旧调用，忽略 `TryDetach()` 的结果。分离后不能读写，创建者仍须调用 `Destroy()` 后才能复用对象。
* `bool Destroy();` : 创建者可直接调用，内部完成本地清理，Linux 还会标记段待删除。全部成功返回 `true` 并放弃所有权；其他映射或句柄仍在时，系统可能稍后才回收。非所有者调用（含成功后再次调用）返回 `false`，不重复清理。

如果创建或打开失败后还需要复用实例，先检查 `IsOwner()`。所有者调用 `Destroy()`，其余调用 `TryDetach()`。失败时保留该实例，记录错误并排除原因后重试，不要把析构当成成功回执。

**数据存取函数:**

* `void* GetAddress() const;` : 获取附加的共享内存段在当前进程中的起始地址。如果未附加，返回 `nullptr`。注意：直接使用此指针进行多线程/多进程读写需要用户自行实现同步。
* `size_t Write(size_t offset, const uint8_t* data, size_t size);` : 在指定偏移量向共享内存段写入数据。进行了边界检查。返回实际写入字节数。
* `size_t Write(size_t offset, const std::vector<uint8_t>& data);` : 在指定偏移量向共享内存段写入 `std::vector<uint8_t>`。
* `size_t Read(size_t offset, uint8_t* buffer, size_t size) const;` : 从指定偏移量读取数据到缓冲区。进行了边界检查。返回实际读取字节数。
* `std::vector<uint8_t> Read(size_t offset, size_t size) const;` : 从指定偏移量读取数据，返回 `std::vector<uint8_t>`。

**状态函数:**

* `size_t GetSize() const;` : 返回 SharedMemory 对象关联的段大小（通常是 `Create` 或 `Open` 时指定的）。
* `bool IsAttached() const;` : 检查 SharedMemory 对象是否已成功附加到 OS 共享内存段。
* `bool IsOwner() const;` : 检查当前进程中的实例是否为创建者。Linux 单线程 fork 后，继承的副本不是所有者，Destroy 返回 false，析构只解除自己的映射。不要在多线程 fork 的子进程中继续使用可能持锁的 C++ 对象。Windows 映射名采用窄字符串系统 API，跨进程建议使用一致的 ASCII 名称。
* `static bool Exists(const std::string& key_or_name);` : （概念性接口，未实现）检查一个共享内存段是否存在。

**示例:** 先用两个对象演示读写顺序。Linux 需先创建一个仅供测试的普通文件作为键；Windows 则改用唯一的 ASCII 映射名。在真实的两个进程间，请额外同步写入完成、读取完成这两个时刻。

```cpp
// 需要 <iostream>、<string>、<vector> 和 MemoryManagement/SharedMemory.h
bool roundTrip(const std::string& key) {
    LSX_LIB::Memory::SharedMemory creator, reader;
    if (!creator.Create(key, 1024) || !creator.IsOwner()) return false;
    const std::vector<uint8_t> message{'H', 'i'};
    bool ok = creator.Write(0, message) == message.size()
           && reader.Open(key, 1024)
           && reader.Read(0, message.size()) == message;
    if (!reader.TryDetach()) {
        std::cerr << "Reader cleanup failed\n";
        ok = false;
    }
    if (!creator.Destroy()) {
        std::cerr << "Owner cleanup failed\n";
        ok = false;
    }
    return ok;
}
```

### 6. Buffer 模块 (`Buffer`)

实现一个可动态调整大小的内存缓冲区。Buffer 含互斥锁，不可拷贝或移动。Buffer、Pipe、SharedMemory 返回字节向量的读取只按实际可读长度分配；高频读可复用调用方的数组。

* **用途:** 通用内存数据处理、临时存储。
* **特点:** 可变大小，线程安全。

**类定义:**

```cpp
class Buffer { ... };
```

**构造函数:**

```cpp
Buffer();       // 创建一个空缓冲区
Buffer(size_t size); // 创建指定初始大小的缓冲区
```

**管理函数:**

* `bool Resize(size_t new_size);` : 调整缓冲区大小。如果新大小小于当前大小，数据会被截断；如果大于，新增字节初始化为 0。超过容器上限时返回 `false` 且不改变原数据。返回 `true` 成功，`false` 失败（如内存不足）。
* `void Clear();` : 清空缓冲区（等同于 `Resize(0)`）。
* `void Fill(uint8_t value);` : 用指定字节值填充整个缓冲区。

**数据存取函数:**

* `uint8_t* GetData();` : 获取指向缓冲区底层数据的指针。注意：直接使用此指针进行多线程读写需要用户自行实现同步，或者确保在指针使用期间没有 `Resize` 或 `Clear` 操作发生。推荐使用 `WriteAt`/`ReadAt`。
* `const uint8_t* GetData() const;` : 获取常量指针。
* `size_t WriteAt(size_t offset, const uint8_t* data, size_t size);` : 在指定偏移量向缓冲区写入数据。返回实际写入字节数。
* `size_t WriteAt(size_t offset, const std::vector<uint8_t>& data);` : 在指定偏移量向缓冲区写入 `std::vector<uint8_t>`。
* `size_t ReadAt(size_t offset, uint8_t* buffer, size_t size) const;` : 从指定偏移量读取数据到缓冲区。返回实际读取字节数。
* `std::vector<uint8_t> ReadAt(size_t offset, size_t size) const;` : 从指定偏移量读取数据，返回 `std::vector<uint8_t>`。

**状态函数:**

* `size_t GetSize() const;` : 返回缓冲区当前的大小（字节数）。
* `bool IsEmpty() const;` : 检查缓冲区是否为空。
* `size_t Capacity() const;` : 返回当前可读写的字节数，等于 `GetSize()`，不是底层预留空间。缩至 8 字节后为 8，`Clear()` 后为 0，不代表已归还全部分配内存。

**示例:**

```cpp
Buffer myBuffer(10); // 10 bytes
myBuffer.Fill(0xAB);
uint8_t data_to_write[] = { 0x11, 0x22, 0x33 };
myBuffer.WriteAt(2, data_to_write, 3); // Write at offset 2
std::vector<uint8_t> read_data = myBuffer.ReadAt(0, 5); // Read 5 bytes from offset 0
// Buffer content: AB AB 11 22 33 AB AB AB AB AB
// read_data content: AB AB 11 22 33
myBuffer.Resize(20);
std::cout << "Buffer size: " << myBuffer.GetSize() << std::endl; // 输出 20
```

### 7. FixedSizeQueue 模块 (`FixedSizeQueue`)

实现一个存储固定大小内存块的有界 FIFO 队列。

* **用途:** 高效地在生产者-消费者模式中传输固定大小的消息或数据块。
* **特点:** 有界（容量由块数量决定），线程安全，支持阻塞和非阻塞存取。

**类定义:**

```cpp
class FixedSizeQueue { ... };
```

**构造函数:**

```cpp
FixedSizeQueue(size_t block_size, size_t block_count); // 创建指定块大小和块数量的队列
```

**管理函数:**

* `void Clear();` : 清空队列。

**数据存取函数 (非阻塞):**

* `bool Put(const uint8_t* data, size_t data_size);` : 将一个数据块放入队列尾部。`data_size` 必须等于 `BlockSize()`。如果队列满或大小不匹配，返回 `false`。
* `bool Put(const std::vector<uint8_t>& data);` : 放入 `std::vector<uint8_t>` 块。
* `bool Get(uint8_t* buffer, size_t buffer_size);` : 从队列头部获取一个数据块。`buffer_size` 必须至少等于 `BlockSize()`。如果队列空或缓冲区太小，返回 `false`。
* `std::optional<std::vector<uint8_t>> Get();` : 获取一个数据块，返回 `std::vector<uint8_t>`。
* `bool Peek(uint8_t* buffer, size_t buffer_size) const;` : 查看队列头部的块（不移除）。行为类似非阻塞 Get。
* `std::optional<std::vector<uint8_t>> Peek() const;` : 查看队列头部的块，返回 `std::vector<uint8_t>`。

**数据存取函数 (阻塞):**

* `bool GetBlocking(uint8_t* buffer, size_t buffer_size, long timeout_ms = -1);` : 阻塞获取块，等待直到队列非空。超时机制同 `Pipe::ReadBlocking`。成功返回 `true`，超时返回 `false`。
* `std::optional<std::vector<uint8_t>> GetBlocking(long timeout_ms = -1);` : 阻塞获取块，返回 `std::optional<std::vector<uint8_t>>`。
* `bool PutBlocking(const uint8_t* data, size_t data_size, long timeout_ms = -1);` : 阻塞放入块，等待直到队列非满。超时机制同 `Pipe::WriteBlocking`。成功返回 `true`，超时返回 `false`。
* `bool PutBlocking(const std::vector<uint8_t>& data, long timeout_ms = -1);` : 阻塞放入块，接收 `std::vector<uint8_t>`。

**状态函数:**

* `bool IsEmpty() const;` : 检查队列是否为空。
* `bool IsFull() const;` : 检查队列是否已满。
* `size_t Size() const;` : 返回队列中当前块的数量。
* `size_t BlockSize() const;` : 返回每个块的大小（字节）。
* `size_t BlockCount() const;` : 返回队列的最大块数量。
* `size_t TotalSize() const;` : 返回队列总的内存占用（`BlockSize() * BlockCount()`）。

**示例:**

```cpp
FixedSizeQueue fsq(16, 100); // 16 bytes per block, 100 blocks capacity
std::vector<uint8_t> my_block(16, 0xAA);
if (fsq.Put(my_block)) {
    std::cout << "Put block successfully." << std::endl;
}
std::vector<uint8_t> received_block(16);
if (fsq.Get(received_block.data(), received_block.size())) {
    std::cout << "Got block successfully." << std::endl;
}

// Example with blocking
std::thread writer([&]{ fsq.PutBlocking(my_block, -1); }); // Infinite wait Put
std::thread reader([&]{ fsq.GetBlocking(received_block.data(), received_block.size(), -1); }); // Infinite wait Get
writer.join();
reader.join();
```

### 8. CircularFixedSizeQueue 模块 (`CircularFixedSizeQueue`)

实现一个存储固定大小内存块的有界循环队列。行为与 `FixedSizeQueue` 类似，底层使用环形索引，满时 `Put()` 返回 `false`。

* **用途:** 需要固定内存占用和等长块的缓冲场景。
* **特点:** 有界，固定容量，线程安全，支持阻塞和非阻塞存取，满时拒绝非阻塞写入。

**类定义:**

```cpp
class CircularFixedSizeQueue { ... };
```

**构造函数:**

```cpp
CircularFixedSizeQueue(size_t block_size, size_t block_count); // 创建指定块大小和块数量的循环队列
```

**管理函数:**

* `void Clear();` : 清空队列。

**数据存取函数 (非阻塞):**

* `bool Put(const uint8_t* data, size_t data_size);` : 将一个数据块放入队列尾部。`data_size` 必须等于 `BlockSize()`。如果队列满或大小不匹配，返回 `false`。
* `bool Put(const std::vector<uint8_t>& data);` : 放入 `std::vector<uint8_t>` 块。
* `bool Get(uint8_t* buffer, size_t buffer_size);` : 从队列头部获取一个数据块。`buffer_size` 必须至少等于 `BlockSize()`。如果队列空或缓冲区太小，返回 `false`。
* `std::optional<std::vector<uint8_t>> Get();` : 获取一个数据块，返回 `std::vector<uint8_t>`。
* `bool Peek(uint8_t* buffer, size_t buffer_size) const;` : 查看队列头部的块（不移除）。行为类似非阻塞 Get。
* `std::optional<std::vector<uint8_t>> Peek() const;` : 查看队列头部的块，返回 `std::vector<uint8_t>`。

**数据存取函数 (阻塞):**

* `bool GetBlocking(uint8_t* buffer, size_t buffer_size, long timeout_ms = -1);` : 阻塞获取块，等待直到队列非空。正数为毫秒超时，零立即检查，负数一直等待。成功返回 `true`，超时返回 `false`。
* `std::optional<std::vector<uint8_t>> GetBlocking(long timeout_ms = -1);` : 阻塞获取块，返回 `std::optional<std::vector<uint8_t>>`。
* `bool PutBlocking(const uint8_t* data, size_t data_size, long timeout_ms = -1);` : 等待空位。正数为毫秒超时，零立即检查，负数一直等待。成功返回 `true`，超时或长度不符返回 `false`。
* `bool PutBlocking(const std::vector<uint8_t>& data, long timeout_ms = -1);` : 阻塞放入块，接收 `std::vector<uint8_t>`。

**状态函数:**

* `bool IsEmpty() const;` : 检查队列是否为空。
* `bool IsFull() const;` : 检查队列是否已满。
* `size_t Size() const;` : 返回队列中当前块的数量。
* `size_t BlockSize() const;` : 返回每个块的大小（字节）。
* `size_t BlockCount() const;` : 返回队列的最大块数量。
* `size_t TotalSize() const;` : 返回队列总的内存占用（`BlockSize() * BlockCount()`）。

**示例:**

```cpp
CircularFixedSizeQueue cfsq(8, 5); // 8 bytes per block, 5 blocks capacity
std::vector<uint8_t> block_a(8, 0xA);
std::vector<uint8_t> block_b(8, 0xB);
for(int i=0; i<5; ++i) cfsq.Put(block_a); // Fill queue
bool added = cfsq.Put(block_b); // false：队列满，已有数据保留
if (auto b = cfsq.Get()) { // 读到原队首 block_a
    // ... check content ...
}
if(auto b = cfsq.Get()) { // Should get block_b
    // ... check content ...
}
```

### 9. FixedSizePipe 模块 (`FixedSizePipe`)

实现一个传输固定大小内存块的管道。功能和行为类似于 `FixedSizeQueue`，但命名更贴近 Pipe 的读写概念。

* **用途:** 高效地在生产者-消费者模式中传输固定大小的消息或数据块，强调数据流的概念。
* **特点:** 有界（容量由块数量决定），线程安全，支持阻塞和非阻塞读写。

**类定义:**

```cpp
class FixedSizePipe { ... };
```

**构造函数:**

```cpp
FixedSizePipe(size_t block_size, size_t block_count); // 创建指定块大小和块数量的管道
```

**管理函数:**

* `void Clear();` : 清空管道。

**数据存取函数 (非阻塞):**

* `bool Write(const uint8_t* data, size_t data_size);` : 写入一个数据块到管道。`data_size` 必须等于 `BlockSize()`。如果管道满或大小不匹配，返回 `false`。
* `bool Write(const std::vector<uint8_t>& data);` : 写入 `std::vector<uint8_t>` 块。
* `bool Read(uint8_t* buffer, size_t buffer_size);` : 从管道读取一个数据块。`buffer_size` 必须至少等于 `BlockSize()`。如果管道空或缓冲区太小，返回 `false`。
* `std::optional<std::vector<uint8_t>> Read();` : 读取一个数据块，返回 `std::vector<uint8_t>`。
* `bool Peek(uint8_t* buffer, size_t buffer_size) const;` : 查看管道头部的块（不移除）。行为类似非阻塞 Read。
* `std::optional<std::vector<uint8_t>> Peek() const;` : 查看管道头部的块，返回 `std::vector<uint8_t>`。

**数据存取函数 (阻塞):**

* `bool ReadBlocking(uint8_t* buffer, size_t buffer_size, long timeout_ms = -1);` : 阻塞读取块，等待直到管道非空。超时机制同 `Pipe::ReadBlocking`。成功返回 `true`，超时返回 `false`。
* `std::optional<std::vector<uint8_t>> ReadBlocking(long timeout_ms = -1);` : 阻塞读取块，返回 `std::optional<std::vector<uint8_t>>`。
* `bool WriteBlocking(const uint8_t* data, size_t data_size, long timeout_ms = -1);` : 阻塞写入块，等待直到管道非满。超时机制同 `Pipe::WriteBlocking`。成功返回 `true`，超时返回 `false`。
* `bool WriteBlocking(const std::vector<uint8_t>& data, long timeout_ms = -1);` : 阻塞写入块，接收 `std::vector<uint8_t>`。

**状态函数:**

* `bool IsEmpty() const;` : 检查管道是否为空。
* `bool IsFull() const;` : 检查管道是否已满。
* `size_t Size() const;` : 返回管道中当前块的数量。
* `size_t BlockSize() const;` : 返回每个块的大小（字节）。
* `size_t BlockCount() const;` : 返回管道的最大块数量。
* `size_t TotalSize() const;` : 返回管道总的内存占用（`BlockSize() * BlockCount()`）。

**示例:**

```cpp
FixedSizePipe fsp(32, 50); // 32 bytes per block, 50 blocks capacity
std::vector<uint8_t> message(32); // Populate message...
if (fsp.Write(message)) {
    std::cout << "Wrote message block." << std::endl;
}
std::vector<uint8_t> received_message(32);
if (fsp.ReadBlocking(received_message.data(), received_message.size(), 500)) { // Wait up to 500ms
    std::cout << "Read message block (blocking)." << std::endl;
} else {
    std::cerr << "Failed to read message block (timeout)." << std::endl;
}
```
---