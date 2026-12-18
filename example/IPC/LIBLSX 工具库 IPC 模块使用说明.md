# LIBLSX 工具库 IPC 模块使用说明

## 先跑一个可验证的例子

**要做的事：同一台 POSIX 设备上的进程间收发。** 先让监听端绑定短路径，再连接客户端；指定超时，使用循环补齐应用协议长度，最后断开客户端和监听端。

从项目根目录执行（先按[入门步骤](../README.md)配置 `build/check`；多配置生成器加 `--config Release` 和 `-C Release`）：

```sh
cmake --build build/check --target example_ipc lsx_tests --parallel 2
(cd build/check && ctest -V -R '^example_ipc$')
```

- **成功时：**支持 Unix 域套接字时提示“双向回环、超时和路径清理验证通过”；环境策略禁止时可返回 77。
- **常见问题：**路径过长、残留文件或套接字策略都会导致绑定失败。仅清理自己创建的路径；Windows 构建不含此入口。
- **跟着源码读：**[可执行演示](../../examples/example_ipc.cpp) · [模块断言](../../examples/test_ipc.cpp)。在 Linux x86 单配置构建中可运行 `./build/check/x86/bin/lsx_tests test_ipc.cpp`；其他目标路径见[平台说明](../Platforms/README.md)。


### Linux 专项验证（另一套构建目录）

在 liblsx 根目录配置并构建后，可单独运行本模块的示例和边界用例。示例退出码 77 和 CTest 的 Skipped 表示环境不支持，不能记为通过。按文件运行时部分用例跳过仍可能返回 0，应查看汇总或逐项使用 CTest。

```bash
cmake -S . -B build/examples -DBUILD_EXAMPLES=ON -DENABLE_TESTS=ON
cmake --build build/examples --target example_ipc lsx_tests
(cd build/examples && ctest --output-on-failure -R '^example_ipc$')
(cd build/examples && ctest --output-on-failure -L '^ipc$')
```

[可运行源码](../../examples/example_ipc.cpp) · [验证入口和环境要求](../../examples/README.md)

### 从同机双向握手开始

服务端先在独立路径调用 `IpcServer::create()`，监听就绪后客户端 `IpcClient::create()` 连接，再由服务端调用 `acceptClient()`。同一服务端对象只有一个活动客户端。 `closeClient()` 仅断开当前连接，`close()` 同时停止监听并清理路径。

流式套接字的 `send()` 负责发送给定字节数，`receive()` 可能只读到其中一部分。示例约定发送三字节，再用一字节应答确认。 `receive()` 返回正数表示实际字节数，返回 0 可能是超时或对端关闭，返回负数表示错误。选择应用专用路径，避免覆盖其他进程的 socket 文件。专项用例覆盖超时、保留已有路径、连接切换、断线和大数据收发。


---

## 目录

1. [模块概述](#模块概述)
2. [模块架构](#模块架构)
3. [快速上手](#快速上手)
4. [API 参考](#api-参考)
5. [超时与阻塞语义](#超时与阻塞语义)
6. [与 DataTransfer 的选型对比](#与-datatransfer-的选型对比)
7. [常见错误用法与规避](#常见错误用法与规避)

---

## 模块概述

IPC 模块基于 Unix domain socket 提供本机进程间的字节流收发（POSIX 平台）。
相比 TCP 环回（127.0.0.1），UDS 不经过网络栈、无端口占用、可用文件权限控制访问。

核心特性：

* **接口风格与 DataTransfer 一致**：create/send/receive/close，学习成本为零
* **RAII fd 管理**：析构自动关闭；服务端仅清理本实例成功绑定的 socket 路径
* **超时可控**：等待接入、读取和发送可预置超时
* **单客户端模型**：处理完当前会话后调用 `closeClient()`，再接受下一位客户端

## 模块架构

```
Include/IPC/
└── IpcSocket.h        # IpcServer + IpcClient 声明
src/IPC/
└── IpcSocket.cpp      # POSIX 实现
```

命名空间：`LSX_LIB::IPC`。仅限 POSIX 平台，主要针对 Linux。请在允许创建文件系统 Unix 域套接字的 Linux 环境执行以上回环与关闭测试。其他 POSIX 目标须单独验收：需要 `MSG_NOSIGNAL` 或 `SO_NOSIGPIPE`，有限时发送还需要 `MSG_DONTWAIT`。Linux 监听队列满时客户端立即失败；若平台返回 EINPROGRESS，仅在已设正超时时等待连接结果。

---

## 快速上手

### 服务端

```cpp
#include "IPC/IpcSocket.h"

LSX_LIB::IPC::IpcServer server("/tmp/lsx_demo.sock");
if (!server.create()) { /* 绑定失败：path 过长或无权限 */ }

// 阻塞等待客户端接入
if (server.acceptClient()) {
    server.send(data, len);                    // 发送
    int n = server.receive(buf, sizeof(buf));  // 接收
}

server.close();   // 关闭并删除 socket 文件
```

### 客户端

```cpp
LSX_LIB::IPC::IpcClient client("/tmp/lsx_demo.sock");
if (!client.create()) { /* 服务端未启动 */ }

client.send(data, len);
int n = client.receive(buf, sizeof(buf));
client.close();
```

---

## API 参考

### IpcServer

| 方法 | 说明 |
|------|------|
| `bool create()` | 创建监听 socket 并绑定；已有路径时绑定失败，保留原路径 |
| `bool acceptClient()` | 无活动客户端时等待接入（可超时）；已有客户端立即返回 false，原连接不变 |
| `bool send(const uint8_t*, size_t)` | 向当前客户端全量发送 |
| `int receive(uint8_t*, size_t)` | 接收：>0 字节数，0=超时或对端关闭，-1=错误 |
| `ReceiveResult receiveWithStatus(uint8_t*, size_t)` | 正容量读取；按下节区分数据、超时、写端关闭与失败 |
| `SendResult sendWithProgress(const uint8_t*, size_t)` | 返回交给本地内核的累计字节数和错误原因 |
| `void closeClient()` | 断开当前客户端（可继续 accept 下一个） |
| `void close()` | 关闭监听并删除 socket 文件 |
| `bool setReceiveTimeout(int ms)` | 设置超时（<=0 永久阻塞） |
| `bool isListening() / hasClient()` | 状态查询 |

### IpcClient

| 方法 | 说明 |
|------|------|
| `bool create()` | 连接服务端 path |
| `bool send / int receive` | 同服务端 |
| `sendWithProgress / receiveWithStatus` | 同服务端 |
| `bool setReceiveTimeout(int ms)` | 超时设置 |
| `void close()` | 关闭连接 |
| `bool isConnected()` | 状态查询 |

---

## 超时与阻塞语义

```cpp
server.setReceiveTimeout(100);   // 100ms
```

* timeout <= 0：永久阻塞（默认）
* 同一监听器每次只允许一个线程等待新连接。并发调用 `acceptClient()` 时，排队和等待连接共用调用开始时的超时预算；到期返回 false。之后再修改超时不会改变已经开始等待的调用。需要立即停止监听时请调用 `close()`，再等待工作线程退出。
* `receive()` 超时或收到 EOF 都返回 **0**。`isListening()`、`hasClient()`、`isConnected()` 仅反映本地对象是否持有相应资源，不能判断对端是否存活。重新连接前请显式 `close()`，服务端切换客户端前使用 `closeClient()`。
* `setReceiveTimeout(ms)` 也用于后续接入和发送。发送时，排队和分段进度共用一份预算。接收超时针对单次系统读取，不保证在读锁队列中等待的总时长。
* `send()` 返回 false 不代表发送了 0 字节。用 `sendWithProgress()` 查看 `bytes` 和 `error`（0 表示全部提交，ETIMEDOUT 表示超时），没有确认或恢复机制时不要整段重发。提交到内核不等于对端已经处理。

在已建立连接且未并发关闭时，可以这样区分接收状态：

```cpp
using namespace LSX_LIB::IPC;
std::uint8_t buf[1024]{};
const auto r = client.receiveWithStatus(buf, sizeof(buf));
switch (r.status) {
case ReceiveStatus::Data:            /* 处理 r.bytes 个字节 */ break;
case ReceiveStatus::Timeout:         /* 按业务需要继续等待或退出 */ break;
case ReceiveStatus::PeerWriteClosed: /* 停止读取；本端仍可能需要回包 */ break;
case ReceiveStatus::Error:           /* 检查 r.error */ break;
}
```

如果应用要派生子进程，建议先 `fork()` 再创建监听器。即使子进程暂时持有继承的描述符，父进程调用 `close()` 也会主动通知自己的等待线程。不要在子进程继续使用或析构继承的服务端对象，以免干扰父进程的监听路径和连接；应尽快 `exec()` 或 `_exit()`。

本端主动关闭也会唤醒读取；此时应结束循环并等待工作线程退出，不能仅凭唤醒结果推断远端状态。

---

## 与 DataTransfer 的选型对比

| 维度 | IPC（UDS） | DataTransfer TCP 环回 |
|------|-----------|----------------------|
| 适用范围 | 仅本机进程 | 本机 + 跨网络 |
| 性能 | 不经网络栈，更快 | 有协议栈开销 |
| 访问控制 | 文件权限 | 需应用层鉴权 |
| 端口占用 | 无（path 即地址） | 需要端口管理 |
| 跨平台 | 仅 POSIX | 全平台 |

**经验法则**：同机进程通信用 IPC；跨设备用 DataTransfer。

---

## 常见错误用法与规避

### 1. socket path 过长

请优先使用受控目录下的绝对路径。Linux 的 sun_path 通常为 108 字节，需为结尾的零保留 1 字节。服务端在首次创建时将相对路径固定为绝对路径；展开后超长会返回 false。客户端相对路径依然按连接时的工作目录解析。

### 2. 残留 socket 文件导致绑定失败

使用应用独享的目录。仅在确认旧服务已停止后，由运维清理残留 socket 文件，再启动服务。

### 3. 接收端假设一次 recv 收到完整消息

UDS 是字节流协议，一次 receive 可能只收到半条消息。消息边界请用
Serialize 模块的长度前缀或 TLV 自行分帧。

### 4. 多客户端并发

这个封装只保存一个活动连接，不提供转交独立连接对象的接口。可顺序处理多个会话；如需同时服务多个客户端，请改用支持连接分发的实现。
