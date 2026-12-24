# DataTransfer 功能验证清单

先看 [使用说明](../../example/DataTransfer/LIBLSX%20%E5%B7%A5%E5%85%B7%E5%BA%93%20DataTransfer%20%E6%A8%A1%E5%9D%97%20%E4%BD%BF%E7%94%A8%E8%AF%B4%E6%98%8E%E6%96%87%E6%A1%A3.md)；这里记录每个功能在哪里使用、如何验证、哪些结果依赖环境。WebSocket 是同一模块的**内置消息接口**，不使用字节流工厂。

## 运行入口

以下命令用于 Linux 单配置构建。WebSocket 只需要 C++17 和操作系统原生接口，链接 liblsx 即可。

```sh
cmake -S . -B build/transport -DENABLE_TESTS=ON -DBUILD_EXAMPLES=ON
cmake --build build/transport --parallel 2 --target lsx_tests example_datatransfer example_websocket
# 仅本地回环和伪终端：排除主动发送广播/组播的两项
(cd build/transport && ctest --output-on-failure \
  -R '^(lsx_(Tcp|Udp|Factory|Serial)[.]|lsx_websocket_tests$|example_(datatransfer|websocket)$)' \
  -E 'BroadcastSendSucceeds|MulticastJoinAndSend')
```

[常规示例](../../examples/example_datatransfer.cpp) 默认不发广播和组播。[WebSocket 示例](../../examples/example_websocket.cpp) 使用回环与预解析地址，不需要外部 HTTP 服务或 DNS。示例中的 `example.test` 仅用于 HTTP Host、Origin 演示。每个对象一次只由一个调用者操作，服务端任务由示例显式启动。

## 常规传输

测试源：[test_datatransfer.cpp](../../examples/test_datatransfer.cpp)。表中为测试套件的用例名，作为 CTest 项运行时在前面加 `lsx_`。

| 功能 | 示例入口 | 自动断言与边界 |
|---|---|---|
| TCP 监听、端口 0、建立连接、收发、关闭单个客户端或整个监听端 | `demo_tcp` | `Tcp.ClientServerLoopback`、`Tcp.LargePayloadTransfer`、`Tcp.ConnectToDeadPortFails`；按字节流累计，不假设一次读取收齐 |
| TCP 非法地址与立即检查 | `demo_tcp` 使用有效数字地址 | `Tcp.InvalidAddressDoesNotConnect` 拒绝错误地址、内嵌 NUL；`acceptConnection(0)` 不等待 |
| TCP 限时等待、取消与重开 | `demo_tcp` 调用 `acceptConnection(1000)` | `Tcp.AcceptTimeoutCancelAndReuse` 验证有限等待、异线程 close、重新监听；`Tcp.ReceiveAllowsReplyCloseAndReuse` 覆盖等待读取期间发送、关闭与重建 |
| 工厂类型、预置收发超时与重建 | `demo_tcp` 通过 `ICommunication` 收发 | `Factory.TcpTypeCreatesInstance`、`Factory.TcpTimeoutSurvivesReaccept`、`Factory.UdpTimeoutSurvivesRecreate`：空闲接收验证超时，未测公网建连或拥塞吞吐 |
| UDP 收发、显式对端回包、无目标拒绝 | `demo_udp` | `Udp.ClientServerRoundtrip`、`Udp.ExplicitRepliesKeepEachDatagramPeer`、`Udp.ServerSendWithoutPeerIsRejected` |
| UDP 空报文、长度、超时与错误输入 | `demo_udp` 检查空报文来源 | `Udp.CompleteTruncatedTimeoutAndZeroCapacity`、`Udp.CloseDuringReadAndReopen`、`Udp.EmptyDatagramIsNotTimeout`、`Udp.OversizedPacketRejectedGracefully`、`Udp.TimeoutsCanBeClearedAndSocketCanBeCreatedAgain`；`receiveFrom` 返回 0 时，AF_INET 对端表示空报文，清空的对端表示超时 |
| UDP 排队期限与目标配置 | 无需远端 | `Udp.ReaderQueueUsesNewCallDeadline`：排队也计入接收超时；`Udp.DestinationValidationKeepsEphemeralBind`：拒绝目的端口 0 与内嵌 NUL，保留本地临时端口 |
| 串口初始化、双向收发与关闭 | `demo_serial`：Linux 伪终端，115200，拒绝不支持的速率 | `Factory.SerialDefaultPreservesRate` 核对省略速率、指定速率和关闭恢复；`Factory.SerialOnInvalidDeviceDoesNotCrash`：明确拒绝不支持的通用毫秒超时与不存在的设备；真实串口、驱动、流控与电气时序需另验收 |
| 串口背压、关闭、重开与完整性 | Linux 伪终端 | `Serial.BackpressureAllowsReadCloseAndReuse`、`Serial.PartialWritesPreserveBinaryStream`；不等同于原生 Windows 或真实串口验收 |
| UDP 广播与组播 | `demo_group_send`，仅手动加 `--group-send` | `Udp.BroadcastSendSucceeds` 验证广播发送；`Udp.MulticastJoinAndSend` 验证入组与发送。仅手动示例进一步检查本机回收，并非跨主机验收 |

**仅在有权限的测试网段执行以下命令。** 广播需要可用的 IPv4 广播路由；组播需要可加入的网络接口、本机组播回环以及允许的防火墙策略。示例会发向 `255.255.255.255` 的临时端口（自动广播用例使用 39084）和 `239.255.0.1:39083`，请在隔离网络运行，避免其他报文干扰。无广播路由（ENETUNREACH）或无入组接口（ENODEV）时，对应的 POSIX 自动用例记为跳过，不计通过。

```sh
(cd build/transport && LSX_ENABLE_LAN_TESTS=1 ctest --output-on-failure -L '^lan$')
# 在生成的可执行文件所在目录
./example_datatransfer --group-send
```

## WebSocket

测试源：[test_websocket.cpp](../../examples/test_websocket.cpp)。CTest 项 `lsx_websocket_tests` 调用 `lsx_tests test_websocket.cpp` 运行以下 `WebSocket.*` 用例；旧头文件与命名空间别名用编译期断言校验。

| 功能 | 示例中的操作 | 自动断言 |
|---|---|---|
| 监听、主动连接、文本、含 NUL 的二进制、空消息与关闭握手 | `listen`、`port`、`accept`、`connect`、`sendText`、`sendBinary`、`receive`、`close`、`isOpen` | `RoundTripTextBinaryEmptyAndClose`，含 70,000 字节二进制和重复关闭 |
| 配置、地址与路由 | 指定 `host`、`connectAddress`、端口与每次 I/O 超时 | `ExplicitNumericRoute`、`InvalidOptionsAndAcceptTimeout`：检查错误地址、预解析回环和监听等待超时后的成功接入 |
| 路径与来源策略 | 监听端和客户端指定目标、Origin | `PathAndOriginPolicy`：路径不匹配、来源不匹配、正常接受 |
| 消息上限、UTF-8 与超时后行为 | 本地超长发送报错，连接仍可收发 | `EnforcesMessageLimitAndRejectsInvalidLocalText`、`ReceiveIdleTimeoutKeepsSession`：边界、对端超限、空闲超时保持连接 |
| 握手时连接提前断开 | 正常路径见回显示例 | `HandshakeEofIsIo`：无 HTTP 字节的对端退出归类为 Io 而非 Protocol |
| 消息长度编码变化 | 代码中直接比较原始字节 | `PayloadLengthTransitions`：两端回环检查 0、1、125、126、127、65535、65536 字节数据 |
| 会话生命周期、连续消息、监听端主动关闭 | 已建立的会话可独立于监听端存在 | `SessionOutlivesListenerAndServerInitiatesClose`：关闭监听、移动会话、连续收取文本/二进制/文本、服务端发起关闭 |

未由这些用例证明的项目：系统 DNS 的最坏耗时、生产网络丢包下的吞吐、跨平台实机表现及真实浏览器互通。原生接口仅明文 `ws://`，TLS 终止、认证和访问控制由部署环境负责。
