# LIBLSX v0.9.0 功能模块使用手册 / Module guide

## 先分清你要做哪件事

| 目的 | 起点 |
|---|---|
| 第一次编译并看看结果 | 安装工具后运行[最小 CMake 工程](../examples/quickstart/README.md)，不必先构建全套示例。 |
| 把源码加到现有 CMake 项目 | 用 `add_subdirectory`；先链接核心目标，再按需加可选扩展。 |
| 使用已安装的 SDK | 用 `find_package(lsx CONFIG REQUIRED)` 和 `lsx::static` 或 `lsx::shared`；找不到时把 **安装前缀**（不是 include 目录）交给 `CMAKE_PREFIX_PATH`。 |
| 验证某个模块是否符合需求 | 先跑对应示例，再看[功能覆盖清单](coverage/README.md)里的专项断言与设备限制。 |

源码按原有模块目录组织：`Include/<模块>/` 是调用入口，`src/<模块>/` 放需要编译的实现，`example/<模块>/` 是原有详细文档，`examples/` 放可运行程序和全部自动断言，`tests/` 保留框架与旧入口。已有代码路径不因入门示例而改变。

[18 模块入门](../example/README.md) · [固定内存与字节序](../example/Embedded/README.md) · [可选组件](../example/Optional/README.md) · [平台选择](../example/Platforms/README.md)

## 从集成到运行

库使用 C++17。仓库内集成时，链接 `lsx_static`（或共享版 `lsx_shared`），由 CMake target 传递头文件路径、线程依赖和编译标准：

```cmake
add_subdirectory(path/to/liblsx)
target_link_libraries(your_app PRIVATE lsx_static)
```

使用预编译包时，将包中 `include/lsx` 加到头文件路径，再链接 `liblsx.a` 或 `liblsx.so`。WebSocket 随 liblsx 提供；推荐通过 CMake 目标传递系统库依赖。使用源代码可按如下方式运行单个示例：

```sh
cmake -S . -B build/guide -DTARGET_TYPE=static -DBUILD_EXAMPLES=ON
cmake --build build/guide --target example_timer lsx_tests -j 2
./build/guide/x86/bin/example_timer
./build/guide/x86/bin/lsx_tests test_timer.cpp
```

把 `timer` 换成下列示例文件去掉 `example_` 和 `.cpp` 后的名字。模块测试名称不总是相同（例如配置模块同时跑 `test_config.cpp` 与 `test_configstore.cpp`）；可在构建目录执行 `ctest -N` 查询当前配置。运行 WebSocket 专项时可用 `lsx_tests test_websocket.cpp`。

## 18 个模块：入口、使用顺序和可运行示例

| 模块 | 建议包含 | 使用顺序与容易忽略的约定 | 示例 |
|---|---|---|---|
| Thread | `Thread/ThreadWrapper.h`、`Thread/Scheduler.h`、`Thread/ThreadPool.h` | 封装单任务用 ThreadWrapper；一次或周期计划用 Scheduler；并行任务用线程池，通过 future 收结果。在所属工作线程之外完成对象的销毁。 | [代码](../examples/example_thread.cpp) |
| DataTransfer | `DataTransfer/CommunicationFactory.h`、`DataTransfer/WebSocket.h` | 按协议选择 TCP、UDP、串口或 WebSocket；前者按字节流或数据报工作，WebSocket 按完整消息工作。 | [常规传输](../examples/example_datatransfer.cpp) · [WebSocket](../examples/example_websocket.cpp) · [详细指南](../example/DataTransfer/LIBLSX%20%E5%B7%A5%E5%85%B7%E5%BA%93%20DataTransfer%20%E6%A8%A1%E5%9D%97%20%E4%BD%BF%E7%94%A8%E8%AF%B4%E6%98%8E%E6%96%87%E6%A1%A3.md) |
| Memory | `MemoryManagement/lsx_memory.h` | 先按字节流、固定块或可变长消息选择 Buffer、Pipe 或 Queue；设置容量并处理空、满和超时。共享内存需约定布局和同步；Linux 只有创建进程负责删除共享段，所有者 Detach 后应先 Destroy 再复用对象。 | [代码](../examples/example_memory.cpp) |
| LockManager | `LockManager/LockGuard.h`、`LockManager/Condition.h` | 用作用域控制锁的生命周期；多锁用 MultiLockGuard，条件等待推荐使用谓词；否则需用循环反复检查条件。不要把耗时 I/O 或未知回调放在持锁区内。 | [代码](../examples/example_lock.cpp) |
| Logger | `Logger/Logger.h` | 配置级别、控制台或文件输出；通过 `LSX_LOG_*` 宏记录；退出前按应用需要刷新。为轮转目录预留权限和空间。 | [代码](../examples/example_logger.cpp) |
| Timer | `Timer/lsx_timer.h` | 用 TimerWheel 安排和取消计时任务，用 Stopwatch 测时长，用 Deadline 表示截止时间。长回调会延迟其他定时器；取消不等待已经被调度的回调完成。 | [代码](../examples/example_timer.cpp) |
| EventBus | `EventBus/lsx_eventbus.h` | 按消息类型订阅，保留 Subscription，再 publish；释放句柄以退订。在调用线程同步分发；不同发布线程可以同时执行同一回调。 | [代码](../examples/example_eventbus.cpp) |
| Serialize | `Serialize/Serialize.h` | 用 Writer 写约定的字段，用 Reader 按相同格式读取并检查状态，原始缓冲区须比 Reader 活得久。跨版本优先用 TLV，明确未知字段与长度的处理。 | [代码](../examples/example_serialize.cpp) |
| IPC | `IPC/IpcSocket.h` | POSIX 下选择受控路径，先创建 IpcServer，再 IpcClient 连接并 accept；用 receiveWithStatus 区分超时和对端关闭写方向；关闭会唤醒阻塞等待；等线程退出后才销毁对象。路径必须可写，勿删除别的进程使用的 socket 文件。 | [代码](../examples/example_ipc.cpp) |
| Result | `Result/Result.h` | 返回 `Ok(value)` 或 `Err(error)`；先判断 `isOk()` / `isErr()` 再解引用分支；无值成功使用 `Result<void>`。 | [代码](../examples/example_result.cpp) |
| Bus | `Bus/Bus.h` | Linux 上先选正确的 /dev 设备和参数，再检查每次打开、探测、传输的结果。示例用注入 fd 验证，不代表板卡电气测试。 | [代码](../examples/example_bus.cpp) |
| Protocol | `Protocol/FrameParser.h` | 根据协议选择头尾或长度规则，确定转义与校验策略，再分块喂入；以解析完成事件为准，不以一次 recv 为一帧。 | [代码](../examples/example_protocol.cpp) |
| Checksum | `Checksum/Checksum.h` | 选择协议规定的 CRC 或和校验，核对初值、反射参数及线上字节序。校验和不是身份认证。 | [代码](../examples/example_checksum.cpp) |
| Crypto | `Crypto/lsx_crypto.h` | 区分加密、摘要、HMAC 和编码：Base64 不是加密；不要把无认证的 AES 模式当安全信道。加解密参数应与对端保持一致。 | [代码](../examples/example_crypto.cpp) |
| Compress | `Compress/Compress.h` | 先确定 raw DEFLATE、zlib、gzip 或 RLE 格式，再用同格式解压并检查返回结果。用 encode/decode 区分空输出和失败，不要把不同封装的压缩流混用。 | [代码](../examples/example_compress.cpp) |
| ConfigStore | `Config/ConfigStore.h` | 加载配置后用带默认值的 getter；可选 bind 或注册回调。成功重新加载会替换旧键，旧值是否继续使用由应用决定。 | [代码](../examples/example_config.cpp) |
| StateMachine | `StateMachine/StateMachine.h` | 定义状态和事件，登记转移、守卫、动作后再分发。超时可由应用驱动或接入 TimerWheel。 | [代码](../examples/example_statemachine.cpp) |
| Channel | `Channel/lsx_channel.h` | 设置非零容量，按阻塞、立即尝试或截止时间收发；先 `close()` 唤醒并排空，再等待线程退出。 | [代码](../examples/example_channel.cpp) |


详细模块文档（含旧版兼容说明）集中在 [README 的模块文档索引](../README.md#模块文档)。从示例运行到实际部署时，Linux 专用功能、硬件权限与网络环境的限制见 [示例验证说明](../examples/README.md#运行环境和硬件验证)。

## 仓库附带的独立组件

这些头文件随仓库或安装目录分发，不等同于 liblsx 默认链接进库的模块。

| 组件 | 入口与使用方式 |
|---|---|
| 只读 INI | [INIReader.h](../Include/Config/INIconfig/INIReader.h)：用文件路径构造，先检查 ParseError，再通过 getter 读取；读写配置选 ConfigStore。 |
| HTTP | [httplib.h](../Include/Http/httplib.h)：按附带 [HTTP 用法](../Include/Http/httplib用法.md) 注册路由并监听，或构造 Client 发请求。可选 TLS 的依赖由调用方配置。HTTP 与 WebSocket 使用独立监听端。 |
| JSON | [json.hpp](../Include/Http/json.hpp)：使用 `nlohmann::json` 构建、解析、`dump()`；对外来数据处理解析和类型错误。 |
| SQLite | [SQLiteDB.h](../Include/SQL/SQLite3/SQLiteDB.h)：构造后调用 createTable、insert、query 等，跨多步需要显式事务。使用时需要目标平台的 sqlite3 头文件及库；预编译随附文件不随 liblsx 的 CMake 安装复制。SQL 条件、排序与列定义只应来自受控输入。 |
| ConfigServer | [ConfigServer.h](../Include/Config/ConfigServer/ConfigServer.h)：依赖 HTTP、JSON 和 SQLite，按构造、initialize、run 的顺序运行；run 会阻塞。不要将未加鉴权的配置接口暴露给公网。 |
| GPIOReader | [GPIOReader.h](../Include/Config/GpioConfig/GPIOReader.h)：需要目标 Linux 提供对应 sysfs GPIO 路径和权限。`hanError()` 只表示初始化；每次读取检查 `tryReadGPIOState(high)` 的返回值，写入前核对线路和方向；示例包不验证真实 GPIO。 |

## English quick reference

Link `lsx_static` or `lsx_shared` from the library CMake build, then pick a runnable example from the table above. Default builds cover the 18 modules; WebSocket is part of DataTransfer and built into liblsx. Start with [the echo example](../examples/example_websocket.cpp). WebSocket does not require any third-party headers or libraries. For platform, ABI and packaging notes see [the release notes](../RELEASE.md).
