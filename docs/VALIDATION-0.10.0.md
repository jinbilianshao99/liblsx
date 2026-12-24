# LIBLSX 0.10.0 验证报告

验证时间：2026-12-24
代码状态：工作树包含 `v0.9.1`（阶段一）与 `v0.10.0`（阶段二）全部未提交改动（基线 HEAD：`f71eda7`）。

## 1. 实跑验证结果

| 项目 | 命令/配置 | 结果 |
|---|---|---|
| **原生 Release 构建与 CTest** | `build/p2`（GCC 16.2.1，`both`，tests + examples + benchmarks） | **0 警告 / 0 错误**；CTest **68 通过 / 0 失败 / 2 跳过**（LAN opt-in），`example_*` **20/20** |
| **原生 `lsx_tests` 全量** | `./build/p2/x86/bin/lsx_tests` | **525 通过 / 0 失败 / 2 跳过**（共 527） |
| **基准程序冒烟** | `bench_frameparser`、`bench_embedded` | 运行通过（`crlf1024_bulk` 0.4312 ns/byte，`length16_bulk` 6.9994 ns/byte） |
| **Crypto 布局检查** | `bash scripts/check-crypto.sh` | **PASS**（AES-128/192/256 头文件与上下文布局） |
| **独立嵌入式编译检查** | `c++ -std=c++17 -fno-exceptions -fno-rtti -Wall -Wextra -Wpedantic -Werror`（`ByteRing`、`AtomicByteRing`、`Endian`、`StaticFrameParser`、`Checksum`） | **通过（0 警告 / 0 错误）** |
| **可选 SQLite + ConfigServer** | `build/p2-sql`（`shared`，`-DLSX_TEST_SQLITE=ON`，SQLite 3.55.0） | **2/2 通过**（`lsx_sqlite_regression`、`lsx_config_server_regression`） |
| **ASan + UBSan** | `build/p2-asan`（Debug，`static`，13 个核心/新增测试文件） | **317 通过 / 0 失败 / 2 跳过**（共 319），无 ASan/UBSan 报错 |
| **Wine 批 1（核心与 AEAD）** | `test_{logger,crypto,checksum,serialize,result,protocol}.cpp`（64-bit xpack MinGW DLL） | **138 通过 / 0 失败 / 0 跳过** |
| **Wine 批 2（传输与 WebSocket）** | `test_{datatransfer,websocket}.cpp`（64-bit xpack MinGW DLL） | **32 通过 / 0 失败 / 6 跳过**（4 项 Linux PTY + 2 项 LAN opt-in） |

Wine 批 2 明确验证通过以下阶段一延后问题的 Windows 路径回归：`Tcp.LocalCloseReturnsNegativeOneFromReceive`、`Tcp.ConnectWithTimeoutAndReceiveWithStatus`、`Udp.CloseDuringReadAndReopen`、`Tcp.ReceiveAllowsReplyCloseAndReuse`、`Udp.ReaderQueueUsesNewCallDeadline`、`WebSocket.PingCustomCloseAndByteStreamAttach`。

## 2. 交叉编译与 DLL 符号核对（仅构建/检查，未在目标硬件运行）

| 目标 | 工具链 | 结果 |
|---|---|---|
| **Windows x86_64（MinGW-w64 GCC）** | `x86_64-w64-mingw32-g++` 15.2.0（`both` + `ENABLE_TESTS=ON`） | **0 警告 / 0 错误**；`liblsx.dll` 中 `lsx_private_` 导出数 = **0** |
| **Windows x86_64（LLVM-MinGW Clang）** | `x86_64-w64-mingw32-clang++` 23.1.5（`shared`） | **0 警告 / 0 错误**；`liblsx.dll` 中 `lsx_private_` 导出数 = **0** |
| **Linux ARM32** | `arm-linux-gnueabihf-g++` Linaro 7.5.0（`both` + `ENABLE_TESTS=ON`） | **通过**；修复 `src/Crypto/Aead.cpp` 32 位 `size_t` 的 `-Wtype-limits` 警告后 `lsx_objects` 复核为 **0 警告** |
| **Linux ARM64** | `aarch64-linux-gnu-g++` Linaro 7.4.1（`both` + `ENABLE_TESTS=ON`） | **0 警告 / 0 错误** |

## 3. 未执行 / 需真实环境项

- 本机无 QEMU，未运行 ARM32/ARM64 可执行测试。
- 本机无真实 `/dev/i2c-*`、`/dev/spidev*`、`/dev/gpiochip*` 与物理串口，相关接口通过 socketpair/pipe/PTY 与回环模拟验证；Linux PTY 忽略 `CSIZE/PARENB/CSTOPB` 帧格式位，实际 7E1/8N2/RTS-CTS 需在物理串口验证。
- 本机无 MSVC 与真实 Windows 串口硬件，Windows `OVERLAPPED` 串口实现仅完成 MinGW 交叉编译验证。
- LAN 广播/多播测试默认跳过（需显式设置 `LSX_ENABLE_LAN_TESTS=1`）。
- 未在 Wine 下运行全部 25 个测试文件（本次针对阶段二 Windows 变动模块运行了两批共 170 项，全部通过）。

## 4. 验证过程中发现并修复的问题

1. `examples/test_websocket.cpp` 新增 `MemStream` 缺少 `<condition_variable>`/`<cstring>`/`<mutex>` 与 `LSX_LIB::Result::` 限定 → 已修复。
2. `FrameParser::feed(const uint8_t*, size_t)` 新增的 `SeekHeader` `memchr` 快速路径未检查 `max_frame_ > 0 && header_.size() <= max_frame_ && buf_len_ < max_frame_`，导致 `FrameParser.BulkMatchesBytewiseAtEveryChunkBoundary` 的 `framesRejected()` 计数不一致 → 已补充守卫条件。
3. `GPIOReader::WriteGPIOState()` POSIX 打开缺少 `O_TRUNC`，导致 `GPIOReader.ReportsBufferedWriteFailure` 在 `RLIMIT_FSIZE=0` 下行为与原 `std::ofstream` 不符 → 已补充 `O_TRUNC`。
4. `SerialPort::create()` POSIX 回读强校验 `CSIZE/PARENB/CSTOPB`，而 Linux PTY 驱动忽略这些位 → 改为回读校验波特率（`cfgetospeed`/`cfgetispeed`）。
5. `CommunicationFactory::create()` 未拒绝 `timeout_ms < -1` → 已补充拒绝逻辑。
6. `Scheduler::schedule()` 与 `shutdown()` 并发窗口中 `stopping.empty()` 判断存在竞态 → 增加 `shutting_down` 标志闭环保护。
7. `src/Crypto/Aead.cpp` 的 `validLength()` 在 32 位 ARM32 GCC 7.5 下触发 `-Wtype-limits` → 改为 `#if SIZE_MAX > 0xFFFFFFFFULL` 条件编译。
