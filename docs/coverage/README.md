# 模块功能覆盖清单

以公开功能项为口径，分别记录**可运行示例**、**自动断言**以及**依赖实机或网络环境的验收**。这不是分支覆盖率报告；不能用用例数替代功能覆盖，也不能把跳过的项目算为通过。

## 范围和执行

```sh
cmake -S . -B build/coverage -DTARGET_TYPE=static -DBUILD_EXAMPLES=ON \
  -DENABLE_TESTS=ON
cmake --build build/coverage --target example_check -j 2
```

WebSocket 始终编入 liblsx。使用 `ctest -N` 查验当前平台注册的项目。`example_check` 先核对示例与测试文件的对应关系，再执行测试；映射存在不是运行通过。WebSocket 回环用例不依赖 POSIX IPC 或板级总线测试。保留网络和硬件分类：

- **软件离线：**使用本地数据、假时钟或有界等待，按每项实际断言计。
- **回环或模拟：**TCP、UDP 与 WebSocket 回环；串口伪终端；IPC 域套接字；总线注入 fd；GPIO 临时文件。模拟通过不代表实机验收。
- **特定网络／目标板：**广播、组播、真实串口、电气时序、SPI/I²C 设备及寄存器只在具备前置条件时验收。若环境不具备条件，记录跳过原因，不将跳过变为成功。
- **独立附带组件：**旧 ConfigServer、原始 HTTP／JSON、SQLite 驱动不属于 18 个 liblsx 模块的默认示例套件；集成前应按相应依赖和环境另验收。

## 18 个模块的执行入口

下表的实际测试实现均在 [examples/](../../examples/)，[tests/](../../tests/) 保留兼容入口与测试框架。

| 模块 | 示例目标 | 模块用例源文件 |
|---|---|---|
| Thread | `example_thread` | `test_thread.cpp` |
| DataTransfer | `example_datatransfer`；`example_websocket` | `test_datatransfer.cpp`；`test_websocket.cpp` |
| Memory | `example_memory`、`example_embedded` | `test_memory.cpp`、`test_gapfill.cpp`、`test_embedded.cpp`（含 Serialize 字节序） |
| LockManager | `example_lock` | `test_lock.cpp` |
| Logger | `example_logger` | `test_logger.cpp` |
| Timer | `example_timer` | `test_timer.cpp` |
| EventBus | `example_eventbus` | `test_eventbus.cpp` |
| Serialize | `example_serialize` | `test_serialize.cpp` |
| IPC | `example_ipc` | `test_ipc.cpp` |
| Result | `example_result` | `test_result.cpp` |
| Bus | `example_bus` | `test_bus.cpp` |
| Protocol | `example_protocol` | `test_protocol.cpp` |
| Checksum | `example_checksum` | `test_checksum.cpp` |
| Crypto | `example_crypto` | `test_crypto.cpp` |
| Compress | `example_compress` | `test_compress.cpp` |
| ConfigStore | `example_config` | `test_config.cpp`、`test_configstore.cpp` |
| StateMachine | `example_statemachine` | `test_statemachine.cpp` |
| Channel | `example_channel` | `test_channel.cpp` |

另有 `test_interfaces.cpp`、`test_review_fixes.cpp` 负责公共头文件、跨模块和历史缺陷回归。详细条目见 [网络与 WebSocket](transport.md)、[并发与资源](lifetimes.md)、[数据处理与配置](data.md)、[通用逻辑与板级总线](logic.md)。

## 0.9.0 细项补充

| 功能 | 断言与边界 |
|---|---|
| [ByteRing / Endian](../../examples/test_embedded.cpp) | 容量 1、任意容量回绕、整块与部分操作、输出不变、12,000 步模型对照；大小端已知字节、偏移与短缓冲 |
| [FrameParser](../../examples/test_protocol.cpp) | `ExactLimitRetainsNextHeaderAcrossChunks`、`BulkMatchesBytewiseAtEveryChunkBoundary`：3 种头 × 5 种尾 × 4 种容量 × 6 种分块，共 360 种组合，每块比较回调数据、接收/拒绝数及待处理长度 |
| [ConfigStore](../../examples/test_configstore.cpp) | `InvalidNamesNeverMutateOrNotify`：失败不修改值、不绑定、不回调，等号用在值中可往返 |
| [INIReader 与 GPIO](../../examples/test_config.cpp) | UTF-8 与 ASCII 大小写、文件和流回调；模拟高/低/损坏/丢失，失败保持输出不变 |
| [Buffer](../../examples/test_memory.cpp) | 短操作、超限扩容保留原值、零填充和重叠区间 |
| [计时器](../../examples/test_timer.cpp) | 用单调时钟前后读数核对不同时间单位，避免把调度抢占当成时间换算错误 |
| [可选组件](../../example/Optional/README.md) | 显式启用 `LSX_TEST_SQLITE` 后，`lsx_sqlite_regression` 与 `lsx_config_server_regression` 分开计数 |

[完整用例名称与源码行](../../examples/TEST_CASES.md)按源文件生成；`lsx_tests --list` 查平台实际用例。`cmake -P cmake/check-example-index.cmake` 仅检查入口与命名清单，不替代执行。对照上面的已知功能组与测试，不声称代码行或每个分支全覆盖。
