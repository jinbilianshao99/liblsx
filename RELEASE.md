# LIBLSX 0.10.0｜源码升级说明

本版基于 `v0.9.1`，完成阶段二（嵌入式深度优化与核心模块现代化）。**因多个公共类型二进制布局变化，Linux SONAME 主版本升至 `SOVERSION=4`。** 升级前清空旧构建缓存，在新目录安装，同步更换头文件和库，并重编所有调用者。CMake 包使用精确版本匹配：`find_package(lsx 0.10.0 EXACT CONFIG REQUIRED)`。

## 重要行为变化与 ABI 变更

1. **ABI 升级（`LSX_SOVERSION=4`）**：`FrameParser`（大端长度标志）、`SerialPort`（`SerialConfig`/超时与 Windows `WinSession`）、`TimerWheel`（`Entry::fixed_rate`）、`TcpClient`（`connecting_`/`connectCancelled_`）、`TcpServer`（`acceptWake_`）、`Scheduler`（`Entry`/取消句柄与 `shutting_down`）的内部布局均已更新。
2. **统一唤醒取消模型（解决阶段一延后的 3 项 Windows 阻塞问题）**：
   - 新增内部 `WakeSignal`（POSIX 非阻塞 `pipe2(O_CLOEXEC)`；Windows `CreateEventW`）。
   - Windows TCP/UDP 统一切换为非阻塞句柄 + 接收路径 `WSAEventSelect`/`WSAWaitForMultipleEvents` + 发送路径 `select`（或 POSIX `poll({fd, wake})`）。`close()` 可立即打断对端挂死时的阻塞 `recv`/`recvfrom`/`accept`。
   - POSIX socket 创建与 `accept4` 统一补充 `SOCK_CLOEXEC`（不支持时回退 `FD_CLOEXEC`）。
   - `UdpBroadcast::create()` 通过基类 `UdpClient::createUnlocked(true)` 在同一把锁内原子配置 `SO_BROADCAST`，消除 TOCTOU 窗口；UDP `send`/`sendTo` 快照 `session` 后在对象锁外发送并重试 `EINTR`。
3. **`SerialPort` 与 `CommunicationFactory` 超时行为变化**：
   - `SerialPort::setReceiveTimeout`/`setSendTimeout` 现已真正生效（默认接收 100 ms、发送 0 ms 无总时限；`-1` 或 `0` 表示无限等待；`< -1` 返回 `false`）。
   - Windows `SerialPort` 升级为 `FILE_FLAG_OVERLAPPED` + `WinSession` + `CancelIoEx` + `WaitForMultipleObjects`，支持全双工与实时取消。
   - `CommunicationFactory::create(..., timeout_ms)` 对 `timeout_ms < -1` 返回 `nullptr`，对 `SERIAL` 传 `timeout_ms >= 0` 现在会成功配置超时而非返回 `nullptr`；更新对应测试 `Factory.SerialOnInvalidDeviceDoesNotCrash`。
4. **Logger 增强（保留 `FileWriter` 兼容）**：
   - 保留 `FileWriter(path, maxLines)` 单文件末尾 N 行契约；POSIX 追加改用 `O_NOFOLLOW | O_CLOEXEC`；静态注册表与 `ConsoleWriter` 互斥锁改用不朽堆单例避免 SIOF/析构顺序竞态。
   - `LogFormatter` 改用 `std::chrono::floor<seconds>` 与栈上 `snprintf`，并校验 `localtime_r`/`localtime_s` 返回值（失败回退 UTC/零值 `std::tm`）。
   - `SetOutputMode()` 提供强异常安全（先构造成功再替换旧 writer）；`~Logger()` 调用 `Flush()`；`LSX_LOG_COMMON` 增加 `ShouldLog()` 短路过滤（未达级别不求值消息表达式）。
5. **Bus / GPIO / Protocol / Endian / Result**：
   - `I2cBus::open`/`SpiBus::open` 拒绝空路径与内嵌 NUL；`I2cBus::probe()` 补 `checkInjectedFd()`；`Bus/Transaction.h` 改用线程安全 `strerror_r`；保留 `SpiBus::read(len)` 的 4096 上限契约。
   - `GPIOReader` 改用 `stat(S_ISREG)` + `O_CLOEXEC` + `O_TRUNC` 并移除无条件 `std::cerr` 输出。
   - `FrameParser` 的 `setEnder`/`setEscapeByte`/`disableEscape`/`setLengthField` 自动调用 `reset()`；修复 `extractFrames(nullptr, len)` 空指针问题；扩展 `SeekHeader` `memchr` 与 `use_length_` 批量 `memcpy` 快速路径。
   - `Endian.h` 修复 16 位无符号移位前的 signed `int` 提升问题。
   - `Result.h` 支持 copy-only 成功值、`OkTag<U>`/`ErrTag<U>` 转换构造（保持 `T == E` 无歧义）及惰性 `valueOr`。

## 新增 API

- **Logger**：`RotatingFileWriter`（持久缓冲 `FILE*` 按字节/行数多文件滚动）、`AsyncLogWriter`（有界队列 `Block`/`DropNewest`、序列屏障 `Flush()`、`DroppedCount()`）、`Logger::SetFilePath()`、`Logger::SetCustomWriter()`、`Logger::ShouldLog()`。
- **Timer / Thread**：`Deadline::infinite()` / `immediate()` / `timePoint()`；`TimerWheel::scheduleFixedRate()` / `cancelAll()`；`ThreadPool::submit()` / `pendingTasks()` / `waitIdle()`；`Scheduler::TaskId` / `scheduleOnceWithId()` / `schedulePeriodicWithId()` / `cancel(TaskId)`。
- **DataTransfer**：`TcpReceive` / `TcpStatus`、`TcpClient::connect(timeout_ms)` / `receiveWithStatus()`、`TcpServer::receiveWithStatus()`、`SerialConfig`（`Parity`/`StopBits`/`rtsCts`）与构造重载、`WebSocket::ByteStream`、`WebSocket::Session::attachClient()` / `attachServer()` / `sendPing()` / `close(code, reason)`。
- **Embedded / Protocol / Serialize / Checksum**：`ByteRing::writeSpan()`/`commit()`/`readSpan()`/`consume()`、`AtomicByteRing<N>`（无锁 SPSC）、`FrameParser::disableLengthField()` 与 `setLengthField(..., big_endian)`、`StaticFrameParser<MaxFrame, ...>`（零堆/`-fno-exceptions -fno-rtti`）、`FixedBinaryWriter`、`BinaryReader::readStringView()` / `readBytesView()`、`Checksum::Crc32c`（Slicing-by-4）。
- **Bus / GPIO**：`I2cBus::probeRead()` / `setSlaveAddress()` / `readRegister8At()` / `writeRegister8At()`；`SpiBus::SpiSegment` / `transferBatch()` / `readLarge()`（上限 1 MiB）；`Config::GpioLine`（Linux GPIO chardev v2，旧内核头文件自动降级返回 `Unsupported`）。
- **Crypto**：`Crypto/Aead.h` — 纯 C++17 **RFC 8439 ChaCha20-Poly1305**（`chacha20Poly1305Seal`/`Open` 零堆先验签再解密，`chacha20Poly1305Encrypt`/`Decrypt` 向量接口；便携 radix-$2^{26}$ Poly1305，不依赖 `__uint128_t`）。
- **Result**：`andThen()`、`mapError()`、`orElse()`、`Result<void, E>::map()`、`OkVoid<E>()`。

## 后续（阶段三方向）

- 真实硬件上的 `GpioLine` chardev v2、`SerialPort` 7E1/8N2/RTS-CTS、`I2cBus::probeRead` 与 `SpiBus::transferBatch` 联调。
- MSVC 原生环境下 `liblsx.dll` 导出列表清理（剔除 `lsx_private_*`）与真实 Windows 串口全双工验证。
- `INIReader` 全局命名空间与宏隔离治理。

## 相关文档

- [本版验证报告](docs/VALIDATION-0.10.0.md) · [命名断言索引](examples/TEST_CASES.md) · [功能覆盖矩阵](docs/coverage/README.md)
- 历史版本归档：[0.9.1](docs/RELEASE-0.9.1.md) · [0.9.0](docs/RELEASE-0.9.0.md) · [0.8.5](docs/RELEASE-0.8.5.md)
