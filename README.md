# LIBLSX - 轻量级 C++ 跨平台工具库

[![MIT License](https://img.shields.io/badge/license-MIT-blue)](LICENSE)
![C++17](https://img.shields.io/badge/C++-17-blue.svg)

LIBLSX 是一个面向 **嵌入式 Linux** 的轻量级、自包含 C++17 通用工具库，提供 **18 个模块**：线程管理（Thread）、数据通信（DataTransfer）、内存管理（Memory）、锁管理（LockManager）、日志系统（Logger）、定时器（Timer）、事件总线（EventBus）、二进制序列化（Serialize）、本机进程间通信（IPC）、统一错误处理（Result）、板级总线（Bus: I2C/SPI）、协议帧解析（Protocol）、校验算法（Checksum）、加解密（Crypto）、压缩（Compress）、通用配置（ConfigStore）、状态机（StateMachine）、线程间消息通道（Channel）。

特点：C++17、header-only 与编译模块并存、默认构建不新增外部依赖，提供 x86/arm32/arm64 交叉编译配置。当前版本 **v0.10.0（单库版，`SOVERSION=4`）**。DataTransfer 的 WebSocket 已编入 liblsx，无需额外开关、扩展库或 Boost。各平台注册的测试以构建目录中的 CTest 清单为准。

> **从旧包升级**：清空旧构建缓存，选择全新的安装目录，成套更换头文件和库，重新编译应用、插件与中间库。v0.10.0 将 Linux SONAME 升至 `liblsx.so.4`，新增 `RotatingFileWriter`、`AsyncLogWriter`、统一 `WakeSignal` 取消模型（修复 Windows 阻塞 I/O 关闭挂起）、`SerialConfig` 与超时支持、`WebSocket::ByteStream`/`sendPing`/自定义关闭码、`AtomicByteRing`、`StaticFrameParser`、`Checksum::Crc32c`、`FixedBinaryWriter`、`Config::GpioLine`（Linux chardev v2）、`SpiBus::transferBatch`/`readLarge`、`Result` 链式组合与 RFC 8439 ChaCha20-Poly1305 AEAD。见[升级说明](RELEASE.md)及[本版验证](docs/VALIDATION-0.10.0.md)。

**0.10.0 入口**：[18 个模块的中文指南](example/README.md) · [固定容量接收与字节序](example/Embedded/README.md) · [Windows / Linux × x86、ARM32、ARM64](example/Platforms/README.md) · [全部断言索引](examples/TEST_CASES.md)

## 第一次用 liblsx？先跑通一个小程序

如果只是想知道“能不能编、怎么接入”，先运行 [最小 CMake 项目](examples/quickstart/README.md)。它从内存读一段配置并输出 `sample_rate_hz=1000`，用 CTest 核对结果；不需要网络、Boost、设备权限或系统安装。

在**解压后的源码包根目录**打开终端，使用 CMake 3.15+ 和支持 C++17 的编译器运行：

```sh
cmake -S examples/quickstart -B build/quickstart
cmake --build build/quickstart --config Release --parallel 2
(cd build/quickstart && ctest -C Release -V)
```

看到 `sample_rate_hz=1000` 和 `quickstart ... Passed` 即成功。已有安装好的 SDK 时，可以用同一个示例走 `find_package`，不必再编整库，见[已安装 SDK 用法](examples/quickstart/README.md)。

**下一步只选你要用的模块：**

| 我想做什么 | 先看这里 |
|---|---|
| 读写配置或打日志 | [ConfigStore 示例](examples/example_config.cpp) / [Logger 示例](examples/example_logger.cpp) |
| 两个线程间传递数据 | [Channel 示例](examples/example_channel.cpp) |
| 收发 TCP、UDP、串口或 WebSocket | [原 DataTransfer 使用说明](example/DataTransfer/LIBLSX%20%E5%B7%A5%E5%85%B7%E5%BA%93%20DataTransfer%20%E6%A8%A1%E5%9D%97%20%E4%BD%BF%E7%94%A8%E8%AF%B4%E6%98%8E%E6%96%87%E6%A1%A3.md)；TCP 是字节流，WebSocket 按完整消息读取 |
| 解析数据帧或做二进制编码 | [Protocol 示例](examples/example_protocol.cpp) / [Serialize 示例](examples/example_serialize.cpp) |
| 查所有模块的头文件、调用顺序和测试入口 | [模块使用手册](docs/MODULES.md) |

## 功能特性

### 1. Thread 模块
- **线程生命周期管理**：通过 `ThreadWrapper` 实现线程的启动、停止、暂停、恢复。
- **灵活任务绑定**：支持 Lambda、自由函数、成员函数、函数对象等多种任务类型。
- **任务调度器**：`Scheduler` 支持一次性延迟任务和周期性任务调度。
- **线程池**：`ThreadPool` 支持并发执行任务。用 `requestStop()` 停止接收新任务，已提交的任务继续执行。外部线程调用 `shutdown()` 会等待任务排空，工作线程调用则只发出停止请求。在线程池外销毁对象。
- **跨平台兼容**：基于 C++11 标准线程库，适配 Windows/Linux/macOS。

### 2. DataTransfer 模块
- **统一通信接口**：通过 `ICommunication` 抽象 UDP/TCP/串口等通信协议。
- **多协议支持**：
  - **网络协议**：UDP（客户端/服务器/广播/多播）、TCP（客户端/服务器）。
  - **串口通信**：跨平台串口读写（POSIX 使用非阻塞 fd + poll 等待读写，VMIN=1、VTIME=0，发送无整批总截止时间）。
  - **WebSocket**：客户端和监听端、文本／二进制消息、限长与超时。直接链接 `liblsx`，支持 `ws://`，不实现原生 TLS。见 [DataTransfer 使用说明](example/DataTransfer/LIBLSX%20%E5%B7%A5%E5%85%B7%E5%BA%93%20DataTransfer%20%E6%A8%A1%E5%9D%97%20%E4%BD%BF%E7%94%A8%E8%AF%B4%E6%98%8E%E6%96%87%E6%A1%A3.md)。
- **并发与收包**：TCP 与 UDP 分开协调收发。UDP 新代码可用 `receiveDatagram` 判断报文是否完整；WebSocket 每个对象同一时间只允许一个调用者。
- **工厂模式创建实例**：通过 `CommunicationFactory` 快速创建各类通信实例。

### 3. Memory 模块
- **ByteRing<N>**：对象内固定容量，无堆分配，不覆盖未读数据；支持分段读写、整块读写、窥视与丢弃。
- **模块化设计**：包含 FIFO 队列、管道、循环队列、共享内存、内存缓冲区等组件。
- **线程安全**：容器按接口约定同步；原始指针、共享内存跨进程读写及对象销毁需要调用方协调。
- **灵活的数据结构**：支持固定大小块管理和动态内存缓冲区。
- **平台差异**：基础容器基于 C++17；设备寄存器与 BRAM 入口仅在 Linux 提供。

### 4. LockManager 模块
- **RAII 原则封装**：基于 RAII (Resource Acquisition Is Initialization) 机制，自动管理互斥量的加锁与解锁，确保资源在作用域结束或异常抛出时被正确释放，极大提升并发代码的**安全性、可读性、健壮性和可维护性**。
- **多种锁类型支持**：全面支持 C++ 标准库提供的各类互斥量，包括 `std::mutex` (独占)、`std::recursive_mutex` (递归)、`std::timed_mutex` (定时独占)、`std::shared_mutex` (读写锁) 和 `std::shared_timed_mutex` (定时读写锁)。
- **多锁管理**：`MultiLockGuard` 以 `std::scoped_lock` 协调多个不同且满足 Lockable 要求的锁。不是一次原子操作，也不能解决调用者已经持锁或业务依赖造成的死锁。
- **条件变量**：用已持锁的 `std::unique_lock` 配合 `Condition`。推荐带谓词的等待；不传谓词时必须自行循环检查条件，不能只凭一次唤醒取数据。
- **C++17 标准兼容**：充分利用 `if constexpr`、`std::scoped_lock`、`std::is_same_v` 等 C++17 特性，提供更高效、更简洁的实现。

### 5. Logger 模块
- **多线程安全**：内部使用互斥锁和原子操作，确保在多线程环境下的日志写入安全。
- **跨平台支持**：主要依赖 C++ 标准库，兼容 Windows/Linux/macOS。
- **日志级别控制**：支持 DEBUG, INFO, WARNING, ERROR 四种级别，可动态调整。
- **多种输出目标**：支持控制台 (Console) 和本地文件 (File) 输出。
- **动态切换输出**：可在运行时动态切换日志的输出目标。
- **文件日志轮转**：保留末尾 N 个物理行，检查 `FileErrorCount()` 发现写入异常。超出上限时重写窗口，不适合在实时回调中直接写大文件。
- **灵活配置**：通过 `LoggerConfig` 进行初始化配置。
- **清晰的日志格式**：包含时间戳、线程ID、级别、代码位置 (文件、行号、函数) 和消息。
- **便捷宏定义**：提供 `LSX_LOG_DEBUG`, `LSX_LOG_INFO` 等宏简化日志调用。
- **库标识**：库内部直接输出到 stderr 的错误/警告（如串口打开失败、共享内存创建失败、线程任务异常等）统一带 `[LIBLSX]` 前缀，使用者一眼能区分是库报错还是应用自身打印；经 Logger 输出的正式日志格式不变（时间戳/线程/级别/源码位置由应用自己的 Logger 配置决定）。

### 6. Timer 模块（v0.2.0 新增）
- **单线程多定时器**：TimerWheel 用一个工作线程驱动任意数量的定时器（一次性 + 周期），支持回调内取消自己/再次调度。
- **计时工具**：Stopwatch（ms/us/秒）与 Deadline（超时判断/剩余时间）。
- **对比 Scheduler**：定时器数量多时选 TimerWheel；需要暂停/恢复控制选 Scheduler。

### 7. EventBus 模块（v0.2.0 新增）
- **类型安全发布-订阅**：事件类型即路由键，publish 按顺序同步分发；回调抛出异常会中断本轮分发。
- **RAII 订阅句柄**：Subscription 析构自动退订，支持手动退订、句柄拷贝/移动。
- **回调内安全**：回调中可嵌套 publish、subscribe、unsubscribe（含退订自己）。
- **线程安全**：支持多线程发布，各发布线程的回调可能同时执行，总线销毁自动使句柄失效。

### 8. Serialize 模块（v0.3.0 新增）
- **Endian.h**：按显式长度在未对齐字节上读写大端、小端的 8/16/32/64 位无符号整数。
- **轻量二进制编解码**：小端固定宽度 + varint（LEB128）/zigzag + 长度前缀字符串 + TLV 字段（对齐 protobuf wire format）。
- **读取状态**：格式错误按状态返回，分配失败仍可抛出异常；对变长数据设置上限，保证被借用的原始缓冲区一直有效。
- **协议演化**：TLV 可用 `readFieldHeader` 和 `skipFieldPayload` 跳过未知标签。
- **header-only**，与 DataTransfer 组合构成完整的设备间通信方案。

### 9. IPC 模块（v0.4.0 新增，POSIX）
- **Unix domain socket 封装**：IpcServer/IpcClient，接口风格与 DataTransfer 一致。
- **RAII fd**：析构自动关闭；已有路径时 create 返回失败，close 只清理本实例的 socket。
- **超时与进度**：用 `receiveWithStatus` 区分超时和对端写关闭；部分发送用 `sendWithProgress` 查看进度。

### 10. Result 模块（v0.4.0 新增）
- **Result<T, E> 统一错误处理**：值或错误的二者取一（std::expected 的 C++17 过渡方案）。
- **先判状态再取值**：只从成功状态取 `value()`，只从失败状态取 `error()`。
- **void 特化 + valueOr + map**：覆盖"只关心成败"、默认值、链式变换三种场景。

### 11. Bus 模块（v0.5.0 新增，嵌入式 Linux）
- **I2C / SPI 总线封装**：基于 /dev/i2c-N 与 /dev/spidevX.Y 的 ioctl，寄存器读写/全双工传输。
- **RAII + Result**：fd 自动管理，错误携带 errno 说明。
- **可注入 fd**：无真实硬件也能跑测试（socketpair 回显）。

### 12. Protocol 模块（v0.5.0 新增）
- **流式帧解析**：帧头帧尾 / 长度字段 / 转义字节 / 校验回调四种配置。
- **天然处理粘包半包**：逐字节 feed，状态机切帧，超长/校验失败自动丢弃。
- **缓冲复用**：一般路径复用存储；嵌套回调可能分配独立缓冲。帧视图只在当前回调中有效。

### 13. Checksum 模块（v0.5.0 新增）
- **CRC8 / CRC16-Modbus / CRC16-CCITT-FALSE / CRC32**，标准向量全部验证。
- **sum8 / xor8 / Fletcher16** 使用一次性接口；CRC 支持增量更新。Modbus 线上字节优先使用 `wireBytes()`。

### 14. Crypto 模块（v0.5.0 新增）
- **AES-128/192/256**（ECB/CBC/CTR，PKCS#7 填充），vendored tiny-AES-c（Unlicense）。
- **SHA-256 / HMAC-SHA256 / Base64 / Hex**，库内纯实现，标准向量验证。
- **零外部动态库依赖**，目标板自包含。

### 15. Compress 模块（v0.5.0 新增）
- **DEFLATE / zlib / gzip**（vendored miniz，MIT）+ **RLE**。
- 推荐带状态的 `encode` 和 `decode`，可区分失败和空输出。gzip 按成员校验，共享原文预算（最大 64 MiB）。

### 16. ConfigStore 模块（v0.6.0 新增）
- **通用可读写配置**：INI 文件 load/save，类型安全 get/set（int/double/bool/string）。
- **全局变量绑定**：bind(section, key, &globalVar)，load 或 set 时自动同步到全局变量。
- **变更回调**：`onChange` 通知配置改动；需要等待在途通知完成时，在全部回调之外使用 `removeOnChangeAndWait` 并检查结果。
- **Result 错误处理 + shared_mutex 线程安全**，与既有 INIReader 只读能力并存。

### 17. StateMachine 模块（v0.7.0 新增）
- **完全泛型**：State/Event 可为枚举/字符串/整数/自定义类型，Context 为业务数据引用。
- **可扩展**：转换表运行时注册；通配 ANY 转换；层次状态（父子继承 + 子覆盖）。
- **守卫与动作**：guard/onEntry/onExit/transition action/全局观察钩子；自转换按 UML 触发 exit+entry。
- **超时转换**：内建 tick() 主循环驱动，或可选 TimerWheel 适配器自动时钟驱动。
- **可观测**：转换历史环形缓冲、toDot() 导出 Graphviz；重入 dispatch 排队不递归；recursive_mutex 线程安全。

### 18. Channel 模块

- `Channel<T>` 提供有界 FIFO，支持多生产者、多消费者和可移动的独占消息，例如 `std::unique_ptr<T>`。
- 发送和接收支持阻塞、尝试和单调时钟截止时间三种方式。`try` 不等待队列状态，限时操作约束条件等待，锁竞争和元素构造仍可能耗时，不保证硬实时。适用于采集与处理线程之间传递数据并限制积压。
- `close()` 唤醒等待线程，停止接收新消息，并允许消费者读完已有消息。

[模块使用手册](docs/MODULES.md) · [DataTransfer 使用说明](example/DataTransfer/LIBLSX%20%E5%B7%A5%E5%85%B7%E5%BA%93%20DataTransfer%20%E6%A8%A1%E5%9D%97%20%E4%BD%BF%E7%94%A8%E8%AF%B4%E6%98%8E%E6%96%87%E6%A1%A3.md) · [发布与打包说明](RELEASE.md)

## 快速开始

### 前置条件
- C++17 或更高版本的编译器。
- CMake 3.15+，以及 Make、Ninja 或生成器对应的构建工具。首次试用可以直接运行上面的最小示例，不用安装到系统。

### 运行一个完整示例

示例源码和可执行目标一一对应。下面以 Channel 为例，不需要网络或设备权限：

```sh
cmake -S . -B build/examples -DTARGET_TYPE=static -DBUILD_EXAMPLES=ON
cmake --build build/examples --target example_channel lsx_tests -j 2
./build/examples/x86/bin/example_channel
./build/examples/x86/bin/lsx_tests test_channel.cpp
```

其他模块的公共头文件、调用顺序、错误处理和完整示例见 [模块使用手册](docs/MODULES.md)。WebSocket 与 TCP 同库，按完整消息收发，不复用 TCP 字节流接口；见 [WebSocket 使用指南](docs/WebSocket.md)。

## 模块文档

> 每个模块还提供一个**可编译、可运行、带详细注释**的示例程序，见 [examples/](examples/) 目录
> （配置 `BUILD_EXAMPLES=ON` 后用 CMake 的 `example_check` 目标构建并运行）。

| 模块          | 功能说明                              | 详细文档链接                                                                       |
|---------------|---------------------------------------|------------------------------------------------------------------------------|
| **Thread** | 线程管理与任务调度 | [Thread 模块使用指南](example/Thread/LIBLSX%20%E5%B7%A5%E5%85%B7%E5%BA%93%20Thread%20%E6%A8%A1%E5%9D%97%20%E4%BD%BF%E7%94%A8%E8%AF%B4%E6%98%8E%E6%96%87%E6%A1%A3.md) |
| **DataTransfer** | TCP、UDP、串口、WebSocket | [DataTransfer 使用说明](example/DataTransfer/LIBLSX%20%E5%B7%A5%E5%85%B7%E5%BA%93%20DataTransfer%20%E6%A8%A1%E5%9D%97%20%E4%BD%BF%E7%94%A8%E8%AF%B4%E6%98%8E%E6%96%87%E6%A1%A3.md) |
| **Memory** | 内存管理与数据结构 | [Memory 模块使用指南](example/MemoryManagement/LIBLSX%20%E5%B7%A5%E5%85%B7%E5%BA%93%20Memory%20%E6%A8%A1%E5%9D%97%E4%BD%BF%E7%94%A8%E8%AF%B4%E6%98%8E.md) |
| **LockManager** | RAII 锁管理与并发原语 | [LockManager 模块使用指南](example/LockManager/LIBLSX%20%E5%B7%A5%E5%85%B7%E5%BA%93%20LockManager%20%E6%A8%A1%E5%9D%97%E4%BD%BF%E7%94%A8%E8%AF%B4%E6%98%8E.md) |
| **Logger** | 轻量级多功能日志系统 | [Logger 模块使用指南](example/Logger/LSX_LIB%E5%B7%A5%E5%85%B7%E5%BA%93Logger%20%E6%A8%A1%E5%9D%97%E4%BD%BF%E7%94%A8%E8%AF%B4%E6%98%8E.md) |
| **Timer** | 单线程多定时器与计时工具 | [Timer 模块使用指南](example/Timer/LIBLSX%20%E5%B7%A5%E5%85%B7%E5%BA%93%20Timer%20%E6%A8%A1%E5%9D%97%E4%BD%BF%E7%94%A8%E8%AF%B4%E6%98%8E.md) |
| **EventBus** | 类型安全发布-订阅事件总线 | [EventBus 模块使用指南](example/EventBus/LIBLSX%20%E5%B7%A5%E5%85%B7%E5%BA%93%20EventBus%20%E6%A8%A1%E5%9D%97%E4%BD%BF%E7%94%A8%E8%AF%B4%E6%98%8E.md) |
| **Serialize** | 二进制序列化（varint/TLV） | [Serialize 模块使用指南](example/Serialize/LIBLSX%20%E5%B7%A5%E5%85%B7%E5%BA%93%20Serialize%20%E6%A8%A1%E5%9D%97%E4%BD%BF%E7%94%A8%E8%AF%B4%E6%98%8E.md) |
| **IPC** | 本机进程间通信（Unix domain socket） | [IPC 模块使用指南](example/IPC/LIBLSX%20%E5%B7%A5%E5%85%B7%E5%BA%93%20IPC%20%E6%A8%A1%E5%9D%97%E4%BD%BF%E7%94%A8%E8%AF%B4%E6%98%8E.md) |
| **Result** | 统一错误处理类型 | [Result 模块使用指南](example/Result/LIBLSX%20%E5%B7%A5%E5%85%B7%E5%BA%93%20Result%20%E6%A8%A1%E5%9D%97%E4%BD%BF%E7%94%A8%E8%AF%B4%E6%98%8E.md) |
| **Bus** | I2C / SPI 板级总线（Linux） | [Bus 模块使用指南](example/Bus/LIBLSX%20%E5%B7%A5%E5%85%B7%E5%BA%93%20Bus%20%E6%A8%A1%E5%9D%97%E4%BD%BF%E7%94%A8%E8%AF%B4%E6%98%8E.md) |
| **Protocol** | 通用协议帧解析（找帧头帧尾） | [Protocol 模块使用指南](example/Protocol/LIBLSX%20%E5%B7%A5%E5%85%B7%E5%BA%93%20Protocol%20%E6%A8%A1%E5%9D%97%E4%BD%BF%E7%94%A8%E8%AF%B4%E6%98%8E.md) |
| **Checksum** | CRC / 和校验 / 异或校验 | [Checksum 模块使用指南](example/Checksum/LIBLSX%20%E5%B7%A5%E5%85%B7%E5%BA%93%20Checksum%20%E6%A8%A1%E5%9D%97%E4%BD%BF%E7%94%A8%E8%AF%B4%E6%98%8E.md) |
| **Crypto** | AES / SHA-256 / HMAC / 编码 | [Crypto 模块使用指南](example/Crypto/LIBLSX%20%E5%B7%A5%E5%85%B7%E5%BA%93%20Crypto%20%E6%A8%A1%E5%9D%97%E4%BD%BF%E7%94%A8%E8%AF%B4%E6%98%8E.md) |
| **Compress** | DEFLATE / zlib / gzip / RLE | [Compress 模块使用指南](example/Compress/LIBLSX%20%E5%B7%A5%E5%85%B7%E5%BA%93%20Compress%20%E6%A8%A1%E5%9D%97%E4%BD%BF%E7%94%A8%E8%AF%B4%E6%98%8E.md) |
| **ConfigStore** | 可读写配置 + 全局变量绑定 | [ConfigStore 模块使用指南](example/Config/LIBLSX%20%E5%B7%A5%E5%85%B7%E5%BA%93%20ConfigStore%20%E6%A8%A1%E5%9D%97%E4%BD%BF%E7%94%A8%E8%AF%B4%E6%98%8E.md) |
| **StateMachine** | 通用可扩展有限状态机 | [StateMachine 模块使用指南](example/StateMachine/LIBLSX%20%E5%B7%A5%E5%85%B7%E5%BA%93%20StateMachine%20%E6%A8%A1%E5%9D%97%E4%BD%BF%E7%94%A8%E8%AF%B4%E6%98%8E.md) |
| **Channel** | 有界线程间消息队列与关闭排空 | [Channel 模块使用指南](example/Channel/README.md) |


## 项目状态与贡献

- **当前版本**：v0.9.1
- **模块数**：18 个；WebSocket 为 DataTransfer 内置功能，另附 HTTP／JSON／SQLite 等组件
- **测试覆盖**：功能入口与限制见 [示例功能验证说明](examples/README.md)，平台不可用项不计为通过。
- **支持平台**：Linux 与 Windows 的 x86-32 / x86-64 / ARM32 / ARM64 构建路径；Linux 硬件接口、POSIX IPC 和实测范围见[平台矩阵](example/Platforms/README.md)。

## 构建方式（v3.0 构建系统）

### 本机编译（同时产出静态库 + 动态库）
```bash
mkdir -p build/both && cd build/both
cmake ../.. -DCOMPILER_TARGET=x86 -DTARGET_TYPE=both
make -j
# 产出：build/both/x86/static/liblsx.a  build/both/x86/shared/liblsx.so.0.9.1（SONAME 为 liblsx.so.3）
```

### 验证内置 WebSocket

```bash
cmake -S . -B build/ws -DENABLE_TESTS=ON -DBUILD_EXAMPLES=ON
cmake --build build/ws --target lsx_tests example_websocket -j 2
(cd build/ws && ctest --output-on-failure -R '^(lsx_websocket_tests|example_websocket)$')
```

示例和测试开关只生成验证程序，不影响库的功能。安装后只需链接 `lsx::static` 或 `lsx::shared`，两者都含 WebSocket；`lsx_websocket_tests` 是 CTest 测试名，不是独立的库或可执行目标。Windows 的系统库由 CMake 目标自动处理。
一键构建可用 `./build_all.sh -p x86 --examples -j2`。见 [DataTransfer 使用说明](example/DataTransfer/LIBLSX%20%E5%B7%A5%E5%85%B7%E5%BA%93%20DataTransfer%20%E6%A8%A1%E5%9D%97%20%E4%BD%BF%E7%94%A8%E8%AF%B4%E6%98%8E%E6%96%87%E6%A1%A3.md)。

### 交叉编译（x86 / arm32 / arm64）
编译器选择已交给标准 toolchain 文件（`toolchains/*.cmake`），不再硬编码路径：
```bash
mkdir -p build/arm64 && cd build/arm64
cmake ../.. -DCMAKE_TOOLCHAIN_FILE=../../toolchains/arm64.cmake -DCOMPILER_TARGET=arm64 -DTARGET_TYPE=both
make -j
# 产出 arm64 架构的 liblsx.a / liblsx.so，归档在 build/arm64/arm64/ 下
```
arm32 同理，toolchain 前缀可通过 `-DARM32_TOOLCHAIN_PREFIX=...` 覆盖。

### TARGET_TYPE 选项
- `both`（默认）：同时构建 `lsx_static` 与 `lsx_shared`
- `static` / `shared`：只构建其一
- 如需生成可执行示例，请启用 `BUILD_EXAMPLES=ON`；库目标不再支持缺少 `main()` 的 `TARGET_TYPE=executable`。

启用 `ENABLE_TESTS` 或 `BUILD_EXAMPLES` 时，`both` 和 `static` 模式链接静态库，`shared` 模式链接动态库。v0.8.5 更改了部分 C++ 类布局，从旧版升级请用新头文件重新编译应用和所有依赖该库的组件。

### 集成到其他 CMake 项目

```cmake
add_subdirectory(path/to/liblsx)
target_link_libraries(your_app PRIVATE lsx_static) # shared 模式使用 lsx_shared
```

库目标会向调用方传递头文件搜索路径、C++17 要求和线程依赖。

### 安装
```bash
make install   # 头文件按模块装入 <prefix>/include/lsx/，库装入 <prefix>/lib/
```

## 测试

`examples/test_*.cpp` 存放实际测试，`tests/` 保留兼容入口、框架与 CTest 注册，覆盖 18 个模块；WebSocket 专项也由 `lsx_tests` 运行。详细编写与运行规范见 **[tests/README.md](tests/README.md)**。

    mkdir -p build && cd build
    cmake .. -DCOMPILER_TARGET=x86 -DTARGET_TYPE=both -DENABLE_TESTS=ON
    make -j
    ctest --output-on-failure          # 或直接 ./x86/bin/lsx_tests

测试文件和覆盖内容（点击查看断言；实际用例数以本次构建运行结果为准）：

| 测试文件 | 覆盖模块 |
|----------|----------|
| [test_thread.cpp](examples/test_thread.cpp) | 线程生命周期/调度/线程池并发关闭 |
| [test_embedded.cpp](examples/test_embedded.cpp) | 固定容量字节队列、模型对照、大端和小端 |
| [test_timer.cpp](examples/test_timer.cpp) | TimerWheel/Stopwatch/Deadline |
| [test_datatransfer.cpp](examples/test_datatransfer.cpp) | TCP/UDP 回环、广播、多播、串口 |
| [test_lock.cpp](examples/test_lock.cpp) | 全锁类型/Condition/MultiLockGuard |
| [test_memory.cpp](examples/test_memory.cpp) | Buffer/Pipe/FIFO/队列/SharedMemory |
| [test_logger.cpp](examples/test_logger.cpp) | 级别过滤/轮转/并发写入 |
| [test_eventbus.cpp](examples/test_eventbus.cpp) | 发布订阅/嵌套分发/句柄语义 |
| [test_serialize.cpp](examples/test_serialize.cpp) | varint/TLV/损坏输入/协议演化 |
| [test_ipc.cpp](examples/test_ipc.cpp) | UDS 回环/大载荷/超时/断线 |
| [test_result.cpp](examples/test_result.cpp) | Result 全语义/void 特化/map |
| [test_bus.cpp](examples/test_bus.cpp) | I2C/SPI 注入 fd 路径 |
| [test_protocol.cpp](examples/test_protocol.cpp) | 帧头帧尾/粘包半包/转义/校验 |
| [test_checksum.cpp](examples/test_checksum.cpp) | CRC8/16/32 标准向量 |
| [test_crypto.cpp](examples/test_crypto.cpp) | AES 标准向量/SHA-256/HMAC/编码 |
| [test_compress.cpp](examples/test_compress.cpp) | DEFLATE/zlib/gzip/RLE 回环 |
| [test_config.cpp](examples/test_config.cpp) / [test_configstore.cpp](examples/test_configstore.cpp) | INIReader 与 ConfigStore 绑定/回调 |
| [test_statemachine.cpp](examples/test_statemachine.cpp) | 泛型 FSM/层次/超时/重入/并发 |
| [test_interfaces.cpp](examples/test_interfaces.cpp) / [test_gapfill.cpp](examples/test_gapfill.cpp) | 头文件自包含/接口回归/补盲 |
| [test_review_fixes.cpp](examples/test_review_fixes.cpp) | 已修复问题的回归验证 |
| [test_channel.cpp](examples/test_channel.cpp) | 容量/超时/关闭排空/多生产者多消费者 |
| [test_websocket.cpp](examples/test_websocket.cpp) | 回环、消息上限、Origin/路径校验、关闭和超时 |

测试框架为库内自带的极简框架（tests/test_framework.h）：LSX_TEST(suite, name) 注册 + LSX_EXPECT_TRUE/EQ/NEAR 断言，无需外部依赖。测试曾直接暴露并推动修复多个死锁/失效缺陷（见更新日志）。

## 更新日志

### v0.9.1

- 阶段一审查缺陷修复与下游无缝升级 API：修复 Windows `FileWriter` `"wbx"`、POSIX 轮转权限、状态机守卫回退/回调 UAF/重入 `forceState`、线程/定时器 `Control*` TLS ABA、ARM32 `TimerWheel` 长超时空转、`ThreadPool` 跨 DLL TLS、`BRAMMapper` 高物理地址与 FD 泄漏、`RegisterAccess` 直连 `mmap`、Windows `SharedMemory::Create` 独占语义、`Compress` 32 位上界溢出与 gzip 成员复用/上限、`Crypto` 常数时间 unpad 与安全擦除/空指针/溢出防护、`ConfigStore` BOM/节头注释/次正规数/长文件名/Windows UTF-8、`ConfigServer`/`SQLiteDB`/`INIReader` 修复、WebSocket 边界超时与关闭握手合规性、Windows TCP/UDP/SerialPort/IPC 修复及 LLVM-MinGW DLL 私有符号剔除。
- 新增 `Compress::decodeTo`、`Crypto::Sha256`、`Crypto::randomBytes`/`randomFill`、`ConfigStore::tryGet`、`ConfigStore::load(path, maxBytes)`、`DataTransfer::errorMutex`。
- 详见[升级说明](RELEASE.md)与[本版验证](docs/VALIDATION-0.9.1.md)。

### v0.9.0（历史记录）

- 修复满帧后下一帧头丢失与 Qt 空宏冲突，新增普通分隔帧批量路径；新增无堆分配 `ByteRing` 与 `Endian`。
- 校验 INI 键名、区分 GPIO 读取失败、明确 Buffer 短操作和超限语义；旧接口保留。详见 [升级清单](RELEASE.md)。
- 补充 Linux i686、ARM 与 Windows MinGW 工具链，Windows 不再整组关闭可移植的配置、日志和内存测试。可选 SQLite 不进入默认库。
- [性能复现](benchmarks/README.md) · [测试矩阵](docs/coverage/README.md) · [本轮实测与限制](docs/VALIDATION-0.9.0.md)。

### v0.8.5（历史记录）

- 按 v0.8.4 审查清单处理 58 项，覆盖并发、边界处理、可选 SQLite 服务和 SDK。逐项见[整改对照](docs/REMEDIATION-0.8.5.md)，平台限制见[本版验证](docs/VALIDATION-0.8.5.md)。
- WebSocket 仍属于 DataTransfer，只链接 liblsx；不添加 Boost、外部依赖或 WebSocket 构建开关。默认普通测试不跑局域网广播和组播。
- Linux 动态库 SONAME 升至 `liblsx.so.3`。升级请看[迁移与构建说明](RELEASE.md)。

### v0.8.4（历史记录）

- unified 修订：沿用无 Boost 的 C++17 原生套接字实现，WebSocket 直接编入 liblsx；保留 DataTransfer 公开接口和兼容头，移除原扩展库及开关。请在新的构建目录中重新生成，避免误用原先的缓存和 SDK。

- 修订 UDP 截断、I²C 事务完成计数、gzip 多成员和日志轮转；同步资源所有权、订阅退订、定时状态与协议回调重入约定。
- 统一动态库 SONAME 为 `liblsx.so.2`。沿用原说明目录，详见[整改对照](docs/REMEDIATION.md)。

- WebSocket 并入 DataTransfer，保留旧源码入口，应用仅需链接 liblsx。
- 修订 TCP／UDP 超时、连接和空报文处理；修订线程、定时器、EventBus、IPC 和共享内存的生命周期边界。
- 加固打包隔离，拆分 WebSocket 专项，补充示例功能核对和平台验收说明。修复同型 `Result<T,T>` 和长度帧末尾转义的边界行为。

### v0.8.3（历史记录，不适用于当前构建）

- 新增可选 WebSocket 客户端与监听端，提供独立消息接口和当时的 Boost.Beast 后端（已在 v0.8.4 noboost 中移除），不改动原有 DataTransfer API。
- 新增完整模块导航、WebSocket 使用指南、回显示例、5 项专项测试和 Linux 发布打包入口。
- 默认构建继续关闭 WebSocket；启用后支持明文 `ws://`，不包含原生 TLS。发布包、验证范围及旧系统兼容说明见 [RELEASE.md](RELEASE.md)。

### v0.8.2

- 修复解压处理不完整数据、等值比较、线程与定时器的对象生命周期，以及 TCP 发送超时。
- 修复共享内存边界和同步、帧尾转义、配置重载通知及 Scheduler 任务回收。同步更新相关模块的用法文档。
- TCP 和 UDP 的超时值为零或负数时清除超时。ConfigStore 成功加载时整体替换旧配置并发送变更通知。FrameParser 的长度字段宽度仅支持 1、2 或 4 字节，其他值会抛出 `std::invalid_argument`。
- 深度测试增至 304 项。发布包提供 Linux x86-64、ARMv7 hard-float、AArch64 和 Windows x86-64 的静态库、动态库和头文件。

### v0.8.1

- 加固状态机、定时器和线程包装器的生命周期管理以及回调重入行为。
- 修复协议处理与二进制反序列化的边界检查，恢复循环固定块队列的负超时等待行为。
- 保护 IPC socket 路径归属，采用原子替换保存配置，拒绝 POSIX 不支持的波特率。
- 为 UDP 增加显式对端回包接口，为队列增加快照查询，并保留 EventBus 回调状态。
- 扩充回归测试至 298 项。

### v0.8.0

- 新增有界线程间消息通道 Channel，支持截止时间与关闭后排空。
- 改进 ThreadPool 停止流程、EventBus 订阅句柄转移及 CMake 下游集成。
- 完善 18 个模块的使用指南和可验证示例，新增 `example_check` 构建目标。

### v0.7.0（2026-11-11）—— 通用状态机模块 + 文档体系完善
- **文档体系完善**：README 开头更新为 17 模块全貌与嵌入式 Linux 定位；模块文档表修复断裂（合并为一张 17 行连续表）、补齐 StateMachine；测试章节从"53 用例/五大模块"更新为 257 用例完整覆盖清单；新增 **[tests/README.md](tests/README.md)** 测试套件使用说明（框架、编写规范、运行方式、扩展方法、常见问题）；修正许可证链接指向错误的 google 搜索。
- **新增 StateMachine 模块**：StateMachine<State, Event, Context> 完全泛型 FSM（header-only），运行时扩展转换表、通配 ANY、层次状态（父子继承/子覆盖）、守卫与动作、自转换 UML 语义、超时转换（tick 主循环驱动 + 可选 TimerWheel 适配器）、转换历史/DOT 导出/观察钩子、重入 dispatch 排队、recursive_mutex 线程安全。
- **新增 21 个深度测试**（总计 257），覆盖枚举/字符串/整数三种状态类型、守卫拒绝、通配优先级、层次回退、超时重排、重入排队、并发 4x100、DOT 导出、TimerWheel 集成；三轮稳定全过，三平台零警告交叉编译。

### v0.6.0（2026-11-11）—— 配置模块 + 全库接口审查
- **新增 ConfigStore 模块**：通用可读写配置（INI load/save + 类型安全 get/set + 全局变量绑定 bind + 变更回调 onChange + Result 错误 + shared_mutex 线程安全）。既有 INIReader 只读能力保持不变。
- **全库接口审查**（62 个公共头文件）：系统扫描自包含性、命名一致性、const 正确性、RAII、多态析构、线程安全声明、危险 API。
- **修复 27 个头文件不自包含**：跨模块扁平 include 统一改为带模块前缀路径（32 文件），62 头全部单独编译通过。
- **修复 CircularQueue::Peek 残留死锁**：持锁调用 IsEmpty() 重入（v0.1.2 修复 Enqueue/Dequeue 时遗漏），改走 IsEmptyUnlocked()。
- **修复 ConfigStore 回调重入死锁隐患**：set/remove 的绑定同步与用户回调改为锁外分发，回调内可安全调用 set/has/remove。
- **FrameParser 加固**：setLengthField 校验 len_bytes ∈ {1,2,4}（其它值曾致位移 UB）；onFrame 拒绝空回调。
- **接口契约显式化**：Buffer 拷贝/移动显式 delete（内部含 mutex，原 = default 实际被编译器拒绝）；SharedMemory 析构语义（仅 Detach 不销毁）文档化；8 个模块补 @thread_safety 线程安全声明；6 个头补缺失的 <utility>；lsx_memory.h 便利头补齐 BRAMMapper/RegisterAccess 并修正文档示例路径。
- **新增 24 个深度测试**（ConfigStore 18 + 接口回归 6，总计 227），三轮稳定全过；三平台零警告交叉编译。
- **新增 ConfigStore 模块**：通用可读写配置（INI load/save + 类型安全 get/set + 全局变量绑定 bind + 变更回调 onChange + Result 错误 + shared_mutex 线程安全）。既有 INIReader 只读能力保持不变。
- **全库接口审查**：系统扫描 62 个公共头文件的自包含性、命名一致性、const 正确性、RAII、多态析构、危险 API。
- **修复 27 个头文件不自包含的系统性缺陷**：跨模块扁平 include 统一改为带模块前缀路径（共 32 文件），现在 62 个公共头文件单独 include 全部编译通过。纯增量改动，源码兼容。
- **新增 24 个深度测试**（ConfigStore 18 + 接口回归 6，总计 227），三轮稳定全过；三平台零警告交叉编译。

### v0.5.0（2026-11-11）—— 嵌入式 Linux 专项迭代
- **新增 Bus 模块**：I2C（I2C_RDWR）/ SPI（SPI_IOC_MESSAGE）Linux 用户态封装，RAII fd、Result 错误、可注入 fd 便于无硬件测试。
- **新增 Protocol 模块**：通用流式帧解析（帧头帧尾/长度字段/转义/校验回调），处理粘包半包与超长帧。
- **新增 Checksum 模块**：CRC8/16-Modbus/16-CCITT-FALSE/32 + sum8/xor8/Fletcher16，标准向量验证，增量式接口。
- **新增 Crypto 模块**：AES-128/192/256（ECB/CBC/CTR，vendored tiny-AES-c Unlicense）、SHA-256、HMAC-SHA256、Base64/Hex、常量时间比较。
- **新增 Compress 模块**：DEFLATE/zlib/gzip（vendored miniz MIT）+ RLE，自动扩容解压与完整性校验。
- **vendor 策略**：所有第三方源码随库编译（宽松许可证），arm32/arm64 交叉编译零外部动态库依赖。
- **新增 73 个深度测试用例**（总计 203），三轮稳定性全过；三平台（x86/arm64/arm32）零警告交叉编译；miniz 流式解压的 MZ_FINISH 陷阱、AES 三密钥长度多实例编译均经测试验证。

### v0.4.0（2026-11-10）
- **新增 IPC 模块**：Unix domain socket 封装（IpcServer/IpcClient），接口与 DataTransfer 一致，RAII fd 管理，残留 socket 文件自动清理，accept/receive/send 全部支持超时。POSIX 平台。
- **新增 Result 模块**：Result<T, E> 统一错误处理类型（std::expected 的 C++17 过渡方案），含 void 特化、valueOr、map 链式变换；header-only。
- **新增 21 个深度测试用例**（总计 130 个），覆盖 IPC 回环/1MB 大载荷/超时语义/断线检测/残留文件清理、Result 全语义边界；三轮稳定性全过。
- **修复 INIReader strncpy 截断警告**：strncpy0 改为显式限长拷贝，-Wall 全库零警告维持。

### v0.3.0（2026-11-10）
- **新增 Serialize 模块**：header-only 二进制编解码（BinaryWriter/BinaryReader），支持小端固定宽度整数、varint/zigzag、长度前缀字符串与 TLV 字段（对齐 protobuf wire format）。面向嵌入式设备间通信协议，与 DataTransfer 组合使用。
- **错误处理设计**：读取失败置 fail 标志返回零值，不抛异常——解析不可信网络输入只需最后统一检查。
- **协议演化支持**：TLV 未知字段自动跳过，新旧版本写入方/读取方可互操作。
- **Config 模块纳入测试**：INIReader 的解析、默认值、大小写不敏感、注释处理、错误报告首次获得用例覆盖。
- **新增 26 个深度测试用例**（总计 109 个），三轮稳定性全过；arm64 交叉编译零警告。

### v0.2.0（2026-11-10）
- **新增 Timer 模块**：TimerWheel（单工作线程驱动任意数量一次性/周期定时器，支持取消与回调内再调度）、Stopwatch、Deadline。对比 Scheduler 的"一任务一线程"模型，大规模定时场景资源占用大幅下降。
- **新增 EventBus 模块**：类型安全发布-订阅总线，RAII 订阅句柄（析构自动退订），回调内嵌套发布/订阅/退订均安全，多线程并发发布支持。
- **新增 30 个深度测试用例**（总计 83 个），两个新模块全部覆盖；三轮稳定性运行全过。
- **新增模块使用文档**：Timer/EventBus 各自的使用说明，含与 Scheduler 的选型对比。

### v0.1.2（2026-11-10）
- **深度测试套件**：新增 tests/ 目录（自带极简测试框架），53 个用例覆盖五大模块，接入 CTest（-DENABLE_TESTS=ON），连续多次全量运行稳定通过。
- **修复 TcpServer::acceptConnection 死锁**：持 mtx 锁期间调用 closeClientConnection() 再次加锁，std::mutex 不可重入，accept 永远执行不到。拆分出不加锁内部实现，accept/close 两条路径均修复。
- **修复 CircularQueue 首次入队死锁**：Enqueue/Dequeue 持锁调用 IsFull/IsEmpty 再次加锁。新增 IsFullUnlocked/IsEmptyUnlocked 内部检查，公开 API 行为不变。
- **修复 ThreadWrapper::restart 永远失效**：restart 内部先 stop()（清空 task_）再 start()（要求 task_ 非空），顺序矛盾导致 restart 从未成功过。现暂存并恢复任务后重新启动。
- 测试直接驱动了以上三个缺陷的发现与回归验证。

### v0.1.1（2026-11-10）
- **构建系统升级到 v3.0**：一次构建同时产出静态库与动态库（TARGET_TYPE=both，也可单独选）；交叉编译改走标准 toolchain 文件机制（内置 toolchains/x86、arm32、arm64.cmake，可覆盖前缀），不再在 CMakeLists 里硬编码编译器路径；产出物按平台归档到 build/<target>/{static,shared}/，动态库接入 SOVERSION（liblsx.so.0.1.1 软链）；源码收集改为只取 src/（旧版把 vendored 三方头也卷进 include 与 glob）；安装规则保留并经过 DESTDIR 实测。
- **修复 Scheduler::shutdown 死锁**：周期任务的退出条件从 getState() == STOPPED 改为 isStopRequested()。原实现中 STOPPED 状态要等 stop() 内部 join 完成后才写入，任务循环与 stop() 互相等待，shutdown 永久阻塞。ThreadWrapper 新增公开方法 isStopRequested() 供任务循环使用。
- **代码结构清理**：移除 17 个 .cpp 文件中误用的 #pragma once（该指令只应出现在头文件）；清理重复 include 与缩进残缺。
- **C++17 正统化**：ThreadPool::enqueue 统一使用 std::invoke_result_t，删除已废弃的 std::result_of 回退分支。
- **构建系统现代化**：project() 声明版本与描述；启用 -Wall -Wextra -Wpedantic 警告基线（警告数 17 → 0）；新增 make install 安装规则（头文件 + 库，排除 vendored 预编译产物）。
- **接口默认实现与预留参数显式化**：ICommunication 超时默认实现、SerialPort 通用超时等处的未使用参数以 (void) 标注并注明预留原因。

### v0.1.0
- 五大核心模块：Thread、DataTransfer、Memory、LockManager、Logger。
- **待开发模块**：配置解析、异步任务队列等。
- **欢迎贡献**：欢迎提交 Issue 或 PR，共同完善功能模块。请遵循项目的代码规范与协议。

## 许可证

本项目采用 **MIT 许可证**。详情请参阅 [LICENSE](LICENSE) 文件。
