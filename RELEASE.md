# LIBLSX v0.8.4 正式版

本版从已交付的 v0.8.3 源码继续修订。修复针对该版本审查发现，未改变项目默认关闭 WebSocket 的选择。本文件不是 GitHub 发布记录。

## 升级先读

1. **不要覆盖旧的安装目录。** 选一个新的 SDK 前缀，使用本包配套头文件、静态库或动态库，删除应用的旧 CMake 缓存并重新编译所有依赖方，包括插件。候选包与本包的项目版本号相同，不能仅靠 `find_package` 的版本过滤识别二者。
2. **核心与 WebSocket 都需要换。** 网络会话、配置、文件写入等类型发生布局调整；WebSocket 也按值返回 `Result`。核心库使用 `liblsx.so.2`，扩展使用 `liblsx_websocket.so.1`。不要更改 SONAME 软链接来复用旧程序。
3. **检查调用方假设。** UDP 截断不再由旧接口报成功；IPC 活动会话未关闭时拒绝再次接入；I²C 地址限于 0x03～0x77。借用型 Reader 不再接受临时向量。事件退订不等于等待回调结束。配置读写、状态机、压缩、日志等细节见[整改对照](docs/REMEDIATION.md)。
4. **配置与结果类型。** `ConfigStore::ChangeEvent` 增加事件种类，原来按四个成员做结构化绑定的代码需调整；含特殊字符的 `@lsx:` 扩展值由 ConfigStore 解码，不要依赖旧 INIReader 读取。Result 的值或错误类型若移动构造可能抛出异常，不再依赖跨分支赋值，改为构造新结果。
5. **选择合适的包。** 源码精简包保留全部 18 个模块、头文件与示例，仅省略原仓库独立 SQLite 三套预编译 `bin/`、`lib/`。Linux x86_64 SDK 带可选 WebSocket；不适用于 ARM 或 Windows。第一次使用建议先运行 [quickstart](examples/quickstart/README.md)。

## 入门与性能

- 新增 [最小接入项目](examples/quickstart/README.md)。它只用核心库读取内存配置，能够从本地源码或已安装 SDK 编译，同一个 CTest 验证输出。原有示例和说明目录不变。
- Protocol 的帧尾匹配在最后一个字节不同的时候提前结束检查；保留原 API、数据布局和消息语义。新增 [可复现的 FrameParser 基准](benchmarks/README.md)，区分帧尾模式和长度模式。
- 继续在原 DataTransfer 使用说明中扩展内容。基准中的候选版历史数据不代表正式版或 ARM、Windows、真实业务的吞吐量。

## WebSocket 的集成迁移

| 项目 | v0.8.4 |
|---|---|
| 模块与头文件 | DataTransfer：`DataTransfer/WebSocket.h` |
| 命名空间 | `LSX_LIB::DataTransfer::WebSocket`；旧头文件和旧命名空间保留源码兼容 |
| 构建开关 | `ENABLE_WEBSOCKET=ON`，Boost.Beast 1.74+ 头文件 |
| 产物 | `liblsx_websocket`；核心仍是 `liblsx`；SONAME 分别为 `liblsx_websocket.so.1` 和 `liblsx.so.2` |
| CMake target | 构建树 `lsx_websocket_static` / `lsx_websocket_shared`；安装后 `lsx::websocket_static` / `lsx::websocket_shared` |
| 协议 | 明文 `ws://`；不提供原生 `wss://` |

本版修改了部分可实例化 C++ 类的对象布局，**不承诺 v0.8.3 二进制 ABI 兼容**。所有依赖旧版核心库或 WebSocket 扩展的程序均应使用新版头文件重新编译并链接，不能用软链接让旧程序加载新版。不要把 v0.8.3 的启用版和关闭版同名动态库混装。新旧差异及 TCP、UDP、广播、组播和串口用法，见 [DataTransfer 使用说明](example/DataTransfer/LIBLSX%20%E5%B7%A5%E5%85%B7%E5%BA%93%20DataTransfer%20%E6%A8%A1%E5%9D%97%20%E4%BD%BF%E7%94%A8%E8%AF%B4%E6%98%8E%E6%96%87%E6%A1%A3.md)。

## 修复范围

- 网络：持久化收发超时，提供可限时、可取消的 TCP accept，防止无效 TCP 地址落入错误连接地址，发送有效的 UDP 空数据报。WebSocket 数字 IP 直连、域名支持预解析地址，分开报告握手拒绝、传输故障和协议错误。
- 并发：隔离 ThreadPool 普通任务异常；统一 Scheduler 外部关闭等待；TimerWheel 保留周期闭包状态且在锁外释放取消的回调；EventBus 在锁外销毁回调并如实说明并行分发。
- 资源：协调 IPC 关闭和阻塞 I/O；保护连接状态读写；防止 Linux 共享内存所有者复用对象时丢失旧段的销毁责任。
- 功能补盲：`Result<T,T>` 可区分同型的值和错误；FrameParser 对长度帧末尾的合法转义字节即时完成计数并交付帧。
- 构建与验证：独立 WebSocket 测试和库目标；打包隔离 CMake 缓存与安装目录；补齐模块示例与功能验证映射，区分通过、跳过和未验证。

## 从源码构建和验证

```sh
cmake -S . -B build/verify -DTARGET_TYPE=both -DENABLE_WEBSOCKET=ON \
  -DENABLE_TESTS=ON -DBUILD_EXAMPLES=ON
cmake --build build/verify --parallel 2
# 默认仅在本机验证，不发送局域网广播或组播。
(cd build/verify && ctest -C Release --output-on-failure -E 'BroadcastSendSucceeds|MulticastJoinAndSend')
```

单独构建核心时省略 WebSocket 开关。网络、硬件和 Linux 专用模块的条件见 [功能覆盖清单](docs/coverage/README.md)。本次结果见 [验证记录](docs/VALIDATION.md)。这是接口与功能级验证，不是逐行或逐分支覆盖率。目标设备及 Windows／ARM 的实机验收需要相应平台。

## 复现 Linux 包

需要 CMake 3.15+、C++17 编译器和 Boost.Beast 头文件。可用 `LSX_WEBSOCKET_BOOST_INCLUDE_DIR` 指定非标准目录。

```sh
./scripts/package-linux.sh build/package-linux dist
```

首个参数为工作目录的父路径，脚本在其下创建隔离构建目录。目标安装树随包解压，不需要 root 安装，也不会发布或推送代码。旧系统的运行库版本以包内 `BUILD-INFO.txt` 为准，不满足时请从源码编译。

## English summary

This release moves WebSocket under DataTransfer at the source level, preserves the old source include as a forwarding header, and builds the feature as a separate opt-in library. It addresses the previously reported runtime shutdown, message I/O and packaging issues, and adds module-level verification. Test prerequisites and the distinction between simulated and on-device acceptance are documented in the coverage index.
