# LIBLSX 模块示例与验证

[逐模块中文指南](../example/README.md) · [按用例名查断言](TEST_CASES.md) · [跨平台命令](../example/Platforms/README.md)

`example_*.cpp` 是演示，`test_*.cpp` 为每个模块的实际测试，`optional/` 放可选数据库和配置服务的独立回归。`tests/` 仅保留测试框架、注册与旧编译入口。使用 `lsx_tests --list` 可以按目标检查实际编入的用例。源码中条件编译分支的总数不能视为某一目标的运行数量。

18 个模块均有 C++17 功能示例；DataTransfer 的内置 WebSocket 另有独立回显示例。示例按使用顺序展示 API，并检查实际结果。验证失败会打印步骤和原因，并返回非零值，Release 构建也会执行这些检查。

## 只想先跑通一个程序

[quickstart 是独立 CMake 工程](quickstart/README.md)，专门演示如何把 liblsx 链接进你自己的程序。它从内存读取配置，没有网络和硬件依赖。已有 SDK 可直接试 `find_package`；还没有安装则从本地源码构建。下面的 `example_check` 是全套模块验收入口，不必把它当第一步。

## 从零开始

在 liblsx 仓库根目录运行以下命令。以下命令以 Linux 为例，需要 C++17 编译器、CMake 和一个构建工具（如 Make 或 Ninja）。本版要求 CMake 3.15 或更新版本。

```bash
cmake -S . -B build/examples -DBUILD_EXAMPLES=ON
cmake --build build/examples --target example_check -j 4
```

`example_check` 构建并运行模块示例与注册的功能、接口及回归测试。WebSocket 示例和专项测试默认在同一个库上运行。用 `ctest -N` 查看当前配置注册的条目。默认构建静态库和动态库，示例链接静态库。只想构建某一种库时，可在配置命令里加上 `-DTARGET_TYPE=static` 或 `-DTARGET_TYPE=shared`。

## 只学习一个模块

以定时器为例，先运行示例观察调度、取消和期限判断，再运行专项用例检查边界。

```bash
cmake --build build/examples --target example_timer lsx_tests
./build/examples/x86/bin/example_timer
(cd build/examples && ctest --output-on-failure -R '^example_timer$')
```

也可以直接运行指定源文件的用例，例如 `./build/examples/x86/bin/lsx_tests test_timer.cpp`。不提供文件名时会运行完整套件。 `BUILD_EXAMPLES=ON` 会构建专项验证依赖的测试程序，也可启用 `ENABLE_TESTS=ON`，使用 CTest 分别查看核心套件和需要独立记录结果的网络、IPC、WebSocket 专项。

## 功能验证清单

表中的功能由对应示例和模块专项用例共同验证。跨模块组合和历史问题由回归用例验证。不要把同一组用例从多个入口重复执行后计作更多覆盖。

| 模块 | 可运行示例 | 验证场景 |
|---|---|---|
| Thread | [example_thread.cpp](example_thread.cpp) | 任务绑定、启动、停止、暂停、恢复、重启、停止请求、一次与周期调度、future 返回值和异常、并发关闭 |
| DataTransfer | [example_datatransfer.cpp](example_datatransfer.cpp) | TCP 双向收发和大数据流、UDP 数据报、超时和错误、广播、多播、伪终端串口双向收发、工厂 |
| Memory | [example_memory.cpp](example_memory.cpp) | Buffer、Pipe、FIFO、Queue、CircularQueue、两种固定块队列、固定块管道、共享内存及它们的容量、顺序和超时 |
| LockManager | [example_lock.cpp](example_lock.cpp) | 独占、递归、定时及共享锁，多锁反序，条件谓词和单个或全体唤醒 |
| Logger | [example_logger.cpp](example_logger.cpp) | 日志宏、过滤、控制台和文件、动态切换、刷新、元数据、按行轮转、并发写入 |
| Timer | [example_timer.cpp](example_timer.cpp) | 一次和周期定时器、查询、取消、回调内调度、关闭，Stopwatch 三种时间单位与 Deadline |
| EventBus | [example_eventbus.cpp](example_eventbus.cpp) | 按类型分发、多个订阅者、计数、嵌套发布、回调退订、复制和移动句柄、总线销毁 |
| Serialize | [example_serialize.cpp](example_serialize.cpp) | 定宽整数、浮点、布尔、两种 varint、字符串、字节数组、TLV、跳过未知字段及损坏输入 |
| IPC | [example_ipc.cpp](example_ipc.cpp) | 本机监听、连接、接受、双向收发、超时、保留已有路径及清理自身路径、接受后续客户端及关闭 |
| Result | [example_result.cpp](example_result.cpp) | 成功值、错误类型、默认值、成功映射与失败传播、void 特化、复制和移动 |
| Bus | [example_bus.cpp](example_bus.cpp) | I²C 开关与探测、8/16 位地址、块和裸数据，SPI 模式/位宽/频率/位序和半双工、全双工 |
| Protocol | [example_protocol.cpp](example_protocol.cpp) | 帧头帧尾、长度字段、转义、噪声、粘包半包、校验回调、大小限制、重置和批量提取 |
| Checksum | [example_checksum.cpp](example_checksum.cpp) | 4 种 CRC、分段和重置、Modbus 字节序、累加和及其补码、异或、Fletcher16 |
| Crypto | [example_crypto.cpp](example_crypto.cpp) | AES-128/192/256、ECB/CBC/CTR、PKCS#7、SHA-256、HMAC、Base64/Hex、常量时间比较 |
| Compress | [example_compress.cpp](example_compress.cpp) | DEFLATE/zlib/gzip/RLE、级别、校验和、长游程、损坏输入和解压边界 |
| ConfigStore | [example_config.cpp](example_config.cpp) | INI 文件和字符串、类型与默认值、查询、绑定、回调、删除、清空、并发读写、INIReader 兼容 |
| StateMachine | [example_statemachine.cpp](example_statemachine.cpp) | 状态表、动作、守卫、层次、通配、超时、观察、历史、DOT、重入与 TimerWheel 适配 |
| Channel | [example_channel.cpp](example_channel.cpp) | 有界 FIFO、立即尝试、截止时间、关闭唤醒与排空、多生产者和消费者、独占消息和构造异常 |
| Memory / Serialize | [example_embedded.cpp](example_embedded.cpp) | 无堆分配半包接收、网络序长度和小端样本；[边界测试](test_embedded.cpp) |
| DataTransfer / WebSocket | [example_websocket.cpp](example_websocket.cpp) | UTF-8 回显、客户端与监听端、关闭握手 |

更多模块用法和接口说明见 [模块使用手册](../docs/MODULES.md)；测试与示例的对应关系、硬件条件和未验收项见 [功能覆盖清单](../docs/coverage/README.md)。

## 运行环境和硬件验证

套接字示例和验证项需要本机回环网络或 Unix 域套接字权限。测试使用固定端口时由 CTest 串行执行，日志、配置、共享内存键和 IPC 示例使用各次运行独占的临时路径。串口示例需要可用的 Linux `/dev/ptmx`，但不需要外接设备。

Linux I²C/SPI 示例通过注入 fd 验证字节与配置语义。真实总线时序、实体串口、GPIO 以及 `/dev/mem` 或 `devmem` 寄存器访问需要目标板与设备权限，见 [Bus 板卡说明](../README.md#模块文档) 和内存、配置模块指南。外部设备测试应按设备数据手册核对设备路径、引脚和可读写地址。

## 独立构建入门示例

```bash
cd examples
./build_all.sh
./bin/example_timer
```

独立脚本生成默认模块的示例程序，包含 WebSocket 回显程序。运行模块专项用例和跨模块回归使用上面的 CMake 验证入口。

## WebSocket 示例

顶层配置使用 `BUILD_EXAMPLES=ON` 后，构建并运行 `example_websocket`。示例在回环地址启动临时监听端，发送 UTF-8 文本并校验回显；不连接任何外部服务。构建依赖见 [DataTransfer 使用说明](../example/DataTransfer/LIBLSX%20%E5%B7%A5%E5%85%B7%E5%BA%93%20DataTransfer%20%E6%A8%A1%E5%9D%97%20%E4%BD%BF%E7%94%A8%E8%AF%B4%E6%98%8E%E6%96%87%E6%A1%A3.md)。
