# liblsx 0.9.1｜阶段一验证报告

基线：`master` 分支 `f71eda7`（`v0.9.0`）。本轮改动保留在工作树中，未提交、未推送、未修改下游 `lsx-transfer` 仓库。

## 1. 环境

- 宿主：Linux x86-64，GCC 16.2.1，CMake Release / Debug，OpenMP OFF
- 可选依赖：系统 SQLite 3.55.0（仅 `build/p1-sql` 开启 `-DLSX_TEST_SQLITE=ON`）
- 交叉工具链：
  - MinGW-w64 GCC 15.2.0（`/opt/xpack-mingw-w64-gcc-15.2.0-2`）
  - LLVM-MinGW Clang 23.1.5 UCRT（`/opt/llvm-mingw-20261104-ucrt-ubuntu-22.04-x86_64`）
  - ARM32 Linaro GCC 7.5.0（`/opt/gcc-linaro-7.5.0-2019.12-x86_64_arm-linux-gnueabihf`）
  - ARM64 Linaro GCC 7.4.1（`/opt/gcc-linaro-7.4.1-2019.02-x86_64_aarch64-linux-gnu`）
- 本机无 QEMU，Windows 使用 Wine 运行 `lsx_tests.exe` 冒烟用例。

## 2. 本机测试结果（Linux x86-64）

| 检查项 | 结果 | 备注 |
|---|---|---|
| 基线 `lsx_tests`（`v0.9.0` / `f71eda7`） | **489 通过 / 0 失败 / 2 跳过，共 491** | 2 个跳过为须显式授权的 LAN 广播/组播用例 |
| 最终干净构建 `build/p1`（`both`，Release） | **0 警告 / 0 错误** | 产出 `liblsx.a`、`liblsx.so.0.9.1`（`SOVERSION=3`） |
| 最终 `lsx_tests`（`v0.9.1`） | **505 通过 / 0 失败 / 2 跳过，共 507** | 较基线新增 16 条用例，0 失败 |
| `cmake --build build/p1 --target example_check` | **66 / 66 通过（100%，11.16s）** | 20 个示例映射 + 508 个跨平台命名断言索引一致 |
| `scripts/check-crypto.sh` | **PASS** | `AES-128/192/256 header resolution and context layout` |
| `build/p1-sql`（`shared`，`-DLSX_TEST_SQLITE=ON`） | **2 / 2 通过（0.15s）** | `lsx_sqlite_regression` + `lsx_config_server_regression` |
| `build/p1-asan`（Debug，ASan + UBSan） | **199 通过 / 0 失败 / 0 跳过，共 199** | 覆盖 `test_statemachine`、`test_compress`、`test_crypto`、`test_configstore`、`test_thread`、`test_timer`、`test_websocket` |

## 3. 交叉编译与 Windows DLL 检查

| 目标 / 工具链 | 构建结果 | 符号 / 产物核验 |
|---|---|---|
| Windows x86-64 MinGW-w64 GCC 15.2.0 | 通过（静态库 + `liblsx.dll` + 示例 + 测试） | `lsx_private_` 导出数 = **0**；`lsx_tests.exe` 共编入 448 条用例 |
| Windows x86-64 LLVM-MinGW Clang 23.1.5 | 通过（静态库 + `liblsx.dll` + 示例 + 测试） | `lsx_private_` 导出数 = **0**；已导出 `_ZN7LSX_LIB12DataTransfer10errorMutexEv` |
| Linux ARM32 Linaro GCC 7.5.0 | 通过（静态库 + 动态库 + 示例 + 测试） | 仅见 GCC 7.1 `parameter passing` ABI 提示（非错误） |
| Linux ARM64 Linaro GCC 7.4.1 | 通过（静态库 + 动态库 + 示例 + 测试） | 构建成功 |

## 4. Wine 运行结果（Windows x86-64 PE）

- `lsx_tests.exe --list`：列出 **448** 条用例（将 64 位 `libstdc++-6.dll`、`libgcc_s_seh-1.dll`、`libwinpthread-1.dll` 复制到 `build/p1-wine/` 后正常加载）。
- `wine build/p1-wine/lsx_tests.exe test_compress.cpp test_crypto.cpp test_logger.cpp test_configstore.cpp`：**99 通过 / 0 失败 / 1 跳过，共 100**（实测覆盖 Windows `FileWriter` `_sopen_s` 独占创建与轮转、`Compress` LLP64 64 位上界 39.1 MB 不可压缩数据往返、`Crypto::randomBytes` `BCryptGenRandom`、`ConfigStore` UTF-8 宽路径及次正规浮点）。
- 额外尝试同时运行 6 个测试文件（`test_memory`、`test_memory_cleanup`、`test_statemachine`、`test_thread`、`test_timer`、`test_websocket`）在 120s `timeout` 下停在 `ThreadPool.WorkerShutdownCanCoincideWithExternalShutdown`，未计为通过。

## 5. 未验证范围与延后项

1. **未实机验证**：真实 Windows（MSVC、COM 串口、Winsock、`SharedMemory`）、ARM32/ARM64 目标板（`/dev/mem` 权限、`BRAMMapper` / `RegisterAccess`、SPI/I²C/GPIO 电气行为）、macOS/BSD（`SO_NOSIGPIPE`、`UdpMulticast`）及 LAN 广播/组播。
2. **本机无 QEMU**：ARM32/ARM64 仅完成交叉编译与链接，未在目标指令集下运行。
3. **测试范围说明**：`Host:` 头在 `port == 80` 时省略 `:80` 与关闭握手期间收到 `Ping` 不回 `Pong` 通过源码审查验证，未在非特权回环端口搭原始 HTTP 80 端口用例。
4. **延后到阶段二**：`FileWriter` 满行后整文件重写的写放大、Windows TCP `close` 无法打断阻塞 `recv`、Windows UDP `select` 后阻塞 `recvfrom`、Windows `SerialPort` 全双工/重叠 I/O、MSVC 下 DLL `lsx_private_*` 导出清理、`INIReader` 全局命名空间污染。
