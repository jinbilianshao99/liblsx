# LIBLSX 工具库 DataTransfer 模块 使用说明文档

## 先跑一个可验证的例子

**要做的事：在两个通信端之间传送字节。** 先创建服务端并读取实际分配的端口，再用 127.0.0.1 创建客户端；设置有限超时，按实际读写长度累积数据，最后关闭。

从项目根目录执行（先按[入门步骤](../README.md)配置 `build/check`；多配置生成器加 `--config Release` 和 `-C Release`）：

```sh
cmake --build build/check --target example_datatransfer lsx_tests --parallel 2
(cd build/check && ctest -V -R '^example_datatransfer$')
```

- **成功时：**回环 TCP/UDP 成功。Linux 还用伪终端验证串口双向收发；Windows 明示不运行这个伪终端步骤。
- **常见问题：**TCP 一次读取不保证一整帧。超时和对端关闭要分别处理；分段协议交给 FrameParser。Windows 从串口设备管理器核对 COM 号与波特率。
- **跟着源码读：**[可执行演示](../../examples/example_datatransfer.cpp) · [模块断言](../../examples/test_datatransfer.cpp)。在 Linux x86 单配置构建中可运行 `./build/check/x86/bin/lsx_tests test_datatransfer.cpp`；其他目标路径见[平台说明](../Platforms/README.md)。

另见 [WebSocket 说明](../../docs/WebSocket.md)、[回显示例](../../examples/example_websocket.cpp) 和 [完整测试](../../examples/test_websocket.cpp)。

### Linux 专项验证（另一套构建目录）

在 liblsx 根目录运行以下命令（Linux 单配置构建）。首次只检查本机回环、配置校验和伪终端，不会向局域网发广播或多播，也不需要物理串口。

```bash
cmake -S . -B build/examples -DENABLE_TESTS=ON -DBUILD_EXAMPLES=ON
cmake --build build/examples --target example_datatransfer lsx_tests
(cd build/examples && ctest --output-on-failure -R '^example_datatransfer$')
(cd build/examples && ctest --output-on-failure -L '^datatransfer$' -E 'BroadcastSendSucceeds|MulticastJoinAndSend')
```

请确认 CTest 列出了用例且没有失败。`Skipped` 表示没有验证通过该项，应查看原因。如果看见 `No tests were found`，请检查构建目录和测试选项。

[可运行源码](../../examples/example_datatransfer.cpp) · [验证入口和环境要求](../../examples/README.md)

### 一次通信的顺序

| 类型 | 调用顺序 | 如何判定成功 |
|---|---|---|
| UDP | 服务端和客户端分别 `create()`，客户端 `send()`，服务端 `receive()` | 返回的字节数和单个数据报内容吻合 |
| TCP | 服务端 `create()`，客户端连接，服务端 `acceptConnection()` | TCP 是字节流。用固定长度、长度前缀或帧解析器确认消息读完整 |
| 广播、多播 | 选择地址和网络接口，分别创建对象，必要时加入组 | 专项用例验证加入组和发送。跨机器还需在目标接口实测 |
| 串口 | 选择设备路径和波特率，`create()` 后收发 | Linux 示例用伪终端双向收发，实板需要匹配线序和设备配置 |
| WebSocket | 服务端 `listen()/accept()`，客户端 `connect()`，双方收发后 `close()` | 消息类型、完整载荷与关闭状态符合预期 |

`ICommunication` 让调用方共享 `create/send/receive/close` 流程。超时设置需检查返回值。TCP 和 UDP 的正数设置按毫秒计，传 0 或负数可清除超时。TCP 发送用同一份预算计算发送排队和分段写入；它不是连接超时，也不是硬实时保证。如果返回 `false`，对端仍可能已收到一部分数据。Linux 串口使用固定的 100 ms 读取等待，通用超时设置会返回 `false`。UDP 服务端用 `receiveFrom()` 取得本次报文来源，再将其传给 `sendTo()` 回包。旧的 `send()` 无目标地址，仍返回 `false`。当前回环示例使用系统分配的临时端口。TCP／UDP 的收发超时可以在 `create()` 前设置，也会在重建时重新应用。


---

## 目录

1. [概述](#概述)
2. [快速上手](#快速上手)
3. [模块架构](#模块架构)
4. [工厂接口：CommunicationFactory](#工厂接口communicationfactory)
5. [公共接口：ICommunication](#公共接口icommunication)
6. [各通信类型详解](#各通信类型详解)

    * [UDP 客户端（UdpClient）](#udp-客户端udpclient)
    * [UDP 服务器（UdpServer）](#udp-服务器udpserver)
    * [UDP 广播（UdpBroadcast）](#udp-广播udpbroadcast)
    * [UDP 多播（UdpMulticast）](#udp-多播udpmulticast)
    * [TCP 客户端（TcpClient）](#tcp-客户端tcpclient)
    * [TCP 服务器（TcpServer）](#tcp-服务器tcpserver)
    * [串口通信（SerialPort）](#串口通信serialport)
    * [WebSocket](#websocket)
7. [线程安全与日志](#线程安全与日志)
8. [用通信工厂创建客户端](#用通信工厂创建客户端)
9. [FAQ](#faq)

---

## 概述

**DataTransfer 模块** 是 **LIBLSX** 工具库中负责网络与串口通信的跨平台组件，目标：

* **统一接口**：`ICommunication` 抽象 TCP、UDP 和串口；WebSocket 使用独立的消息接口
* **多协议支持**：UDP（客户端/服务器/广播/多播）、TCP（客户端/服务器）、串口、WebSocket
* **跨平台**：Windows + POSIX（Linux/macOS）
* **线程安全**：普通传输类用互斥量保护内部资源；跨线程使用须遵守各类的阻塞与关闭约定。WebSocket 单对象不并发调用
* **资源管理**：RAII 管理 socket/串口句柄，自动清理

---

## 快速上手

1. **包含头文件**

   ```cpp
   #include <iostream>
   #include <vector>
   #include "DataTransfer/CommunicationFactory.h"
   #include "DataTransfer/ICommunication.h"
   #include "DataTransfer/GlobalErrorMutex.h"  // extern std::mutex g_error_mutex
   ```
2. **定义日志宏**

   ```cpp
   #define LOG_INFO(...)  do { std::lock_guard<std::mutex> L(LSX_LIB::DataTransfer::g_error_mutex); std::cout << __VA_ARGS__; } while(0)
   #define LOG_ERROR(...) do { std::lock_guard<std::mutex> L(LSX_LIB::DataTransfer::g_error_mutex); std::cerr << __VA_ARGS__; } while(0)
   ```
3. **创建 & 初始化**

   ```cpp
   using namespace LSX_LIB::DataTransfer;
   auto comm = CommunicationFactory::create(
       CommType::TCP_CLIENT,    // 通信类型
       "192.168.1.100", 8888,   // address, port
       "", 0,                   // serialName, baudRate
       5000                     // timeout_ms
   );
   if (!comm || !comm->create()) {
       LOG_ERROR("初始化失败\n");
       return;
   }
   ```
4. **发送 / 接收**

   ```cpp
   // 发送
   std::vector<uint8_t> data = {0x01,0x02,0x03};
   if (!comm->send(data.data(), data.size())) {
       LOG_ERROR("发送失败\n");
   }
   // 接收
   std::vector<uint8_t> buf(1024);
   int n = comm->receive(buf.data(), buf.size());
   if (n > 0) {
       LOG_INFO("收到 " << n << " 字节\n");
   }
   ```
5. **关闭**

   ```cpp
   comm->close();
   ```

---

## 模块架构

```
LSX_LIB/DataTransfer
├─ ICommunication.h      // 抽象接口
├─ CommunicationFactory.h// 工厂方法
├─ UdpClient.h/.cpp
├─ UdpServer.h/.cpp
├─ UdpReceive.h           // UDP 数据报接收状态
├─ UdpBroadcast.h/.cpp
├─ UdpMulticast.h/.cpp
├─ TcpClient.h/.cpp
├─ TcpServer.h/.cpp
├─ SerialPort.h/.cpp
├─ WebSocket.h/.cpp       // 消息接口，已编入 liblsx
├─ GlobalErrorMutex.h/.cpp // extern std::mutex
└─ …
```

---

## 工厂接口：CommunicationFactory

```cpp
namespace LSX_LIB::DataTransfer {
  enum class CommType {
    UDP_CLIENT, UDP_SERVER,
    UDP_BROADCAST, UDP_MULTICAST,
    TCP_CLIENT, TCP_SERVER,
    SERIAL
  };

  class CommunicationFactory {
  public:
    static std::unique_ptr<ICommunication>
    create(CommType type,
           const std::string& address = "",
           uint16_t port = 0,
           const std::string& serialName = "",
           int baudRate = 0,
           int timeout_ms = -1);
  };
}
```

* **参数说明**

    * `type`：通信类型
    * `address`：网络地址 / 多播组
    * `port`：网络端口
    * `serialName`：串口设备
    * `baudRate`：串口波特率
    * `timeout_ms`：TCP／UDP 的发送/接收超时：工厂参数 `>0` 为毫秒，`0` 清除，负数不额外配置。直接调用 TCP／UDP 的超时 setter 时，非正数清除超时。串口沿用默认参数，若显式要求不支持的通用超时，工厂返回空指针。

---

## 公共接口：ICommunication

```cpp
class ICommunication {
public:
  virtual ~ICommunication() = default;
  virtual bool create() = 0;
  virtual bool send(const uint8_t* data, size_t size) = 0;
  virtual int  receive(uint8_t* buffer, size_t size) = 0;
  virtual void close() = 0;
  virtual bool setSendTimeout(int ms) { (void)ms; return false; }
  virtual bool setReceiveTimeout(int ms) { (void)ms; return false; }
};
```

* **create()**：打开底层资源
* **send()**：发送所有字节
* **receive()**：正数表示收到的字节数，负数表示失败。请传入有效缓冲区和正容量。返回 0 时按下表处理：

  | 类型 | 返回 0 的含义 |
  |---|---|
  | TCP | 接收超时，或对端结束发送；不能把字节流的一次读取视作完整业务消息 |
  | UDP | 接收超时，或一份合法的空数据报。需要区分时用 `receiveDatagram()` |
  | 串口 | 当前读取周期内没有数据 |
* **close()**：释放资源
* **setSend/ReceiveTimeout()**：可选实现，部分类型暂不支持

---

## 各通信类型详解

### UDP 客户端（UdpClient）

```cpp
auto udpC = CommunicationFactory::create(
    CommType::UDP_CLIENT, "192.168.1.200", 9000);
```

* **create()**

    * `socket(AF_INET, SOCK_DGRAM)`
    * 不 bind 本地（可选）
    * 记录服务器地址
* **send()** → `sendto`
* **receive()** → 只返回数据长度，不保留发件人。可用下节的 `receiveDatagram()` 获取数据报状态及来源。
* **目标配置**：客户端、广播和多播的目的端口必须为 1–65535。地址应是合法 IPv4 文本，不能含内嵌 NUL。工厂创建对象不等于设备或套接字已打开，必须检查对象的 `create()` 结果。只有服务端本地绑定才可用 0 让系统分配端口，成功后调用 `port()` 查看。
* **超时**：正数接收超时覆盖等待读锁与取包，两者共用同一份时间预算。客户端、服务端、广播、多播均按本次接收开始时取得的超时设置等待；后续修改不延长或缩短已经开始的接收。调度影响实测耗时，这不是硬实时保证。

### UDP 服务器（UdpServer）

```cpp
auto udpS = CommunicationFactory::create(
    CommType::UDP_SERVER, "", 9000);
```

* **create()**

    * `socket(AF_INET, SOCK_DGRAM)` + `bind(port)` + `SO_REUSEADDR`
* **receive()** → 不缓存客户端地址。要回复时，请为每份数据报保留自己的 `sockaddr_in peer`。
* **send()** → 无目标地址，始终返回 `false`。请用 `sendTo()` 指定对端。
* **receiveDatagram()** → 服务端、客户端、广播和组播均可用。只有 `Complete` 可以处理数据；`Truncated` 表示本次包过大，已消费且不能用下一次读取补齐。旧 `receive()` 和 `receiveFrom()` 在截断时返回 -1。容量为零或空指针在取包前即拒绝。

以下片段可直接放在已创建的 `UdpServer server` 的接收循环内。实际可运行的双方示例见 [example_datatransfer.cpp](../../examples/example_datatransfer.cpp)。

```cpp
using namespace LSX_LIB::DataTransfer;
uint8_t bytes[2048]{};
sockaddr_in peer{};
const auto packet = server.receiveDatagram(bytes, sizeof(bytes), peer);
if (packet.status == UdpStatus::Complete) {
    // packet.bytes 可以是 0：仍然是一份完整的数据报。
    if (!server.sendTo(bytes, static_cast<size_t>(packet.bytes), peer))
        std::cerr << "回包失败\n";
} else if (packet.status == UdpStatus::Truncated) {
    std::cerr << "数据报超出容量，已丢弃\n";
} else if (packet.status == UdpStatus::Error) {
    std::cerr << "接收失败，检查套接字状态\n";
}
// Timeout 时没有收到数据报，按业务需要继续等待或退出。
```

### UDP 广播（UdpBroadcast）

```cpp
auto udpB = CommunicationFactory::create(
    CommType::UDP_BROADCAST, "", 9000);
```

* **基于 UdpClient**
* **create()** 后调用 `setsockopt(SO_BROADCAST)`
* **send()** → 广播地址 `255.255.255.255`

### UDP 多播（UdpMulticast）

```cpp
auto udpM = CommunicationFactory::create(
    CommType::UDP_MULTICAST, "239.0.0.1", 5000);
```

* **create()**

    * `socket` + `bind(port)` + `setsockopt(IP_ADD_MEMBERSHIP)`
* **send()** → 组播地址
* **receive()** → 组播数据

**可选：仅在获准发包的隔离局域网验证广播与多播。** 以下命令只为本次执行开启两个 `lan` 用例，分别向 `255.255.255.255:39084` 和 `239.255.0.1:39083` 发送测试报文。默认不设置这个变量，即使按文件运行 `lsx_tests test_datatransfer.cpp`，也会在创建网络对象前跳过这两项。成功发送并不代表另一台机器已收到。

```bash
(cd build/examples && LSX_ENABLE_LAN_TESTS=1 ctest --output-on-failure -L '^lan$')
```

---

### TCP 客户端（TcpClient）

```cpp
auto tcpC = CommunicationFactory::create(
    CommType::TCP_CLIENT, "10.0.0.1", 8080, "", 0, 3000);
```

* **create()** → `socket()` + `connect()`
* **send()** → 循环 `send()` 保证全发
* **receive()** → `recv()`，0 可能是超时或远端关闭，不能作为完整业务消息
* **超时** → `setsockopt(SO_RCVTIMEO/SO_SNDTIMEO)`

---

### TCP 服务器（TcpServer）

> **v0.1.2 修复**：此前 acceptConnection() 持锁调用 closeClientConnection()
> 造成 mutex 重入死锁，accept 永远无法执行。已修复，下方用法不变。

```cpp
auto tcpS = CommunicationFactory::create(
    CommType::TCP_SERVER, "", 8080);
```

* **create()** → `socket()` + `bind()` + `listen()`
* **特有方法**

  ```cpp
  bool acceptConnection();  // 等待连接，成功后内部保存 connFd
  bool acceptConnection(int timeout_ms); // 负数无限、0 立即、正数限时（毫秒）
  void closeClientConnection();
  ```
* **send/receive** → 基于已 accept 的 `connFd`
* **注意**：仅单连接；多连接需要独立的管理机制。`close()` 可取消正在等待的 accept，但不能代替普通收发的超时。监听端口设为 0 后用 `port()` 读取实际端口。

---

### 串口通信（SerialPort）

```cpp
auto sp = CommunicationFactory::create(
    CommType::SERIAL, "", 0, "/dev/ttyUSB0", 115200);
if (!sp || !sp->create()) {
    // 检查设备名、权限、波特率及驱动配置；不要继续收发。
    return 1; // 本片段假设写在 main() 中
}
// 使用完成后调用 sp->close()。
```

* **create()**

    * 设备名不得含内嵌 NUL；Windows 可用 `"COM12"`，Linux 请按实际设备名替换示例路径。
    * Windows：二进制 8N1，不删除零字节，不启用 XON/XOFF、CTS/DSR 流控。已有固定 DTR/RTS 电平不变，握手或切换模式改为固定启用。每次同步读写配置 100 ms 超时；若超时设置失败，尝试恢复原 DCB、释放句柄并返回 `false`。
    * POSIX：以非阻塞方式打开，使用 `poll()` 分段等待。每次实际读取等待 100 ms，同向排队不计入这个时间。
* **send()** → 处理短写，全部交给系统后才返回成功。POSIX 不设整次发送的总时限；如果设备不再读取，另一线程可用 `close()` 取消。失败时对端可能已收到一部分数据，不要直接重发整个报文。
* **receive()** → `ReadFile` / `read()`，超时返回 0
* **close()** → Windows 关闭句柄；POSIX 先请求取消，等正在使用设备的读写操作退出后恢复终端设置并关闭。销毁对象前仍需等待工作线程退出。
* **波特率**：工厂省略或传入 0 时保留设备已有速率；不主动设置 B0。新手建议显式提供与设备一致的速率。POSIX 关闭时恢复原始配置。
* **超时接口**：通用毫秒设置返回 `false`。创建串口时请省略工厂最后的 `timeout_ms`，显式传入非负超时会让工厂返回空指针。

**从旧版升级**：POSIX 的 `LSX_LIB::DataTransfer::SerialPort` 现在把读写状态放到每次打开独有的会话中，类布局已变化。请同步更新头文件和库，清理旧构建目录并重新编译链接使用方，不能只替换动态库。

---

### WebSocket

WebSocket 属于 DataTransfer，但它收发的是**完整消息**，不经 `CommunicationFactory` 创建，也不继承 `ICommunication`。TCP、UDP、串口继续按上面的方式使用。

#### 1. 构建与链接

**WebSocket 已编入 liblsx，与 TCP、UDP 和串口使用同一个库，不依赖 Boost，也没有单独的功能开关。** 下列命令中两个选项只控制是否构建测试和示例：即便都关掉，库中仍有 WebSocket。新手可以直接在本机运行；不必启动远程服务器，也不用指定任何第三方头文件路径。若用过旧包，请从空构建目录开始。

```bash
cmake -S . -B build/ws -DENABLE_TESTS=ON -DBUILD_EXAMPLES=ON
cmake --build build/ws --target lsx_tests example_websocket -j 2
(cd build/ws && ctest --output-on-failure -R '^(lsx_websocket_tests|example_websocket)$')
```

- 直接集成源码时用 `add_subdirectory(path/to/liblsx)`，按需链接 `lsx_static` 或 `lsx_shared`。无需同时链接两个目标。`lsx_websocket_tests` 是 CTest 的筛选名称，实际测试程序是 `lsx_tests`。
- Linux 使用系统套接字与系统随机源。Windows 使用系统自带的 Winsock 和 BCrypt；CMake 会自动传递依赖，手动链接 Windows 静态库时添加 `ws2_32` 与 `bcrypt`。
- 使用已安装 SDK，以下两行放在已有 `my_app` 目标的 CMake 工程里。仅有动态库时把 `lsx::static` 换成 `lsx::shared`；同时使用其他模块也只链接这一个目标。

  ```cmake
  find_package(lsx CONFIG REQUIRED)
  target_link_libraries(my_app PRIVATE lsx::static)
  ```

- 新代码包含 `DataTransfer/WebSocket.h`，使用 `LSX_LIB::DataTransfer::WebSocket`。旧头 `WebSocket/WebSocket.h` 与旧命名空间仍可用于源代码。由 v0.8.3 升级时须重新编译并链接。

#### 2. 客户端与监听端

下面的客户端连接已运行的 `ws://127.0.0.1:9002/echo` 回显服务：

```cpp
#include "DataTransfer/WebSocket.h"

int main() {
    namespace ws = LSX_LIB::DataTransfer::WebSocket;
    ws::ClientOptions opts;
    opts.host = "127.0.0.1";
    opts.port = 9002;
    opts.target = "/echo";

    auto opened = ws::Session::connect(opts);
    if (opened.isErr()) return 1;
    auto& session = opened.value();
    if (session.sendText("hello").isErr()) return 2;
    auto reply = session.receive();
    if (reply.isErr() || reply.value().type != ws::MessageType::Text ||
        reply.value().payload != "hello") return 3;
    return session.close().isOk() ? 0 : 4;
}
```

监听端使用 `Listener::listen(ServerOptions)`，再用 `accept()` 得到独立的 `Session`。默认只绑定 `127.0.0.1`；端口设为 0 时，调用 `port()` 取得系统分配的端口。用 `target` 精确匹配路径及查询字符串，可用 `allowedOrigin` 限制来源；Origin **不是身份认证**。同时演示双方用法且不需要外部服务的程序，见 [example_websocket.cpp](../../examples/example_websocket.cpp)。

#### 3. 消息、超时与关闭

- `sendText()` 发送 UTF-8 文本；`sendBinary()` 可发送含 NUL 的数据。接收会重组分片，`Text` 或 `Binary` 的空消息不等于 `Closed`。收到 `Closed` 后检查需要记录的 `closeCode` 和关闭原因，并停止复用该会话。
- 默认 I/O 等待 5 秒、每条消息上限 1 MiB，可通过 `Options` 调整。超时应为正值且不超过 24 小时；消息上限可设为 1 字节至 64 MiB。升级握手的请求头和响应头各限 8192 字节。一次 `accept()` 的等待连接和 HTTP 升级握手共用一份预算；超时后可再次 `accept()`；会话 I/O 超时会关闭会话。出站超长消息被拒绝但会话可继续，入站超长消息则关闭会话。
- 数字 IP 直接连接。若已在应用层解析，可通过 `connectAddress` 传数字地址，并继续以原 `host` 握手。系统 DNS 调用不能由本库硬中断。
- 客户端握手和发送帧需要系统安全随机数。若板卡刚启动、系统随机源尚未就绪，操作可能报告 `ErrorCode::Io`；请检查错误详情并等系统随机源就绪，不要用固定值代替。握手摘要不提供身份验证或加密。
- 同一个对象不要同时调用收、发、关或析构；不同会话可分配到不同线程。接收期间会自动处理 Ping/Pong；没有后台收包线程。正常退出用 `close()`，析构只释放资源。
- 原生模块仅支持明文 `ws://`，不提供原生 `wss://`、自动重连、压缩或子协议协商。HTTPS 页面需要加密 WebSocket 时，可通过配置好的 TLS 反向代理对外提供 `wss://`，并在代理或业务侧实现鉴权。

[专项测试](../../examples/test_websocket.cpp) · [功能与验证条件](../../docs/coverage/transport.md)

---

## 线程安全与日志

* **实例锁**：TCP 和 UDP 可以在等待读取时发送。TCP 的同向操作串行，关闭连接会先请求中断读写；发送中尝试修改发送超时可能返回 `false`。UDP 用短轮询检查接收取消，关闭后仍需等待旧调用退出再释放对象或复用固定端口。Windows 串口按实例串行；POSIX 串口读写可以并行，同方向仍串行。应在开始 I/O 前设置有限超时。
* **Windows**：TCP/UDP 构造时按需初始化 Winsock，不需要宿主另行启动；`create()` 会检查启动结果。
* **全局错误锁**：`extern std::mutex g_error_mutex` 保护 `std::cerr` / `std::cout`
* **建议**：使用上述 `LOG_INFO` / `LOG_ERROR` 宏

---

## 用通信工厂创建客户端

下例适合已有测试服务监听 `127.0.0.1:9000` 时调用。独立练习时运行本页开头的示例，它会创建自己的客户端、服务端和伪终端。

```cpp
#include "DataTransfer/CommunicationFactory.h"
#include <array>
#include <cstdint>
#include <iostream>

int main() {
    namespace dt = LSX_LIB::DataTransfer;
    auto client = dt::CommunicationFactory::create(dt::CommType::TCP_CLIENT, "127.0.0.1", 9000);
    if (!client || !client->create()) {
        std::cerr << "请先启动本机 9000 端口的 TCP 测试服务\n";
        return 1;
    }
    const std::array<std::uint8_t, 2> message{0xA5, 0x5A};
    const bool sent = client->send(message.data(), message.size());
    client->close();
    return sent ? 0 : 1;
}
```

## FAQ

1. **UDP 服务器如何回复特定客户端？**

    * 用 `sockaddr_in peer{};` 接收 `UdpServer::receiveFrom(buffer, size, peer)` 返回的发送方地址，再调用 `sendTo(data, size, peer)`。返回 0 时，如果有 IPv4 对端地址，表示收到有效的空数据报；没有对端地址时不能当作一条数据报。
2. **多连接 TCP 服务器？**

    * 此类一次管理一个客户端。关闭当前客户端后，可以继续接受下一个连接。需要同时维护多个连接时使用支持多连接的服务端实现。
3. **串口超时精度不准？**

    * POSIX 使用单调时钟和短轮询，Windows 使用 `COMMTIMEOUTS`。100 ms 是读取等待配置，不包括排队和系统调度延迟。
4. **setSend/ReceiveTimeout 总为 false？**

    * 串口不接受这两个通用设置。POSIX 写入如需提前停止，可由另一线程调用 `close()`。
5. **在多线程中安全使用？**

    * 普通传输应按各类的阻塞与关闭约定使用，销毁前先等待调用线程退出；同一个 WebSocket 对象不并发调用。不同实例互不影响；日志请使用 `LOG_*` 宏。

---
