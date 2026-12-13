# 模块功能覆盖清单

以公开功能项为口径，分别记录**可运行示例**、**自动断言**以及**依赖实机或网络环境的验收**。这不是分支覆盖率报告；不能用用例数替代功能覆盖，也不能把跳过的项目算为通过。

## 范围和执行

```sh
cmake -S . -B build/coverage -DTARGET_TYPE=static -DBUILD_EXAMPLES=ON \
  -DENABLE_TESTS=ON -DENABLE_WEBSOCKET=ON
cmake --build build/coverage --target example_check -j 2
```

只关注默认模块时去掉 `ENABLE_WEBSOCKET=ON`。使用 `ctest -N` 查验当前平台注册的项目。`example_check` 先核对示例与测试文件的对应关系，再执行测试；映射存在不是运行通过。独立的 WebSocket 测试不依赖 POSIX IPC 或板级总线测试。保留网络和硬件分类：

- **软件离线：**使用本地数据、假时钟或有界等待，按每项实际断言计。
- **回环或模拟：**TCP、UDP 与 WebSocket 回环；串口伪终端；IPC 域套接字；总线注入 fd；GPIO 临时文件。模拟通过不代表实机验收。
- **特定网络／目标板：**广播、组播、真实串口、电气时序、SPI/I²C 设备及寄存器只在具备前置条件时验收。若环境不具备条件，记录跳过原因，不将跳过变为成功。
- **独立附带组件：**旧 ConfigServer、原始 HTTP／JSON、SQLite 驱动不属于 18 个 liblsx 模块的默认示例套件；集成前应按相应依赖和环境另验收。

## 18 个模块的执行入口

| 模块 | 示例目标 | 模块用例源文件 |
|---|---|---|
| Thread | `example_thread` | `test_thread.cpp` |
| DataTransfer | `example_datatransfer`；可选 `example_websocket` | `test_datatransfer.cpp`；可选 `test_websocket.cpp` |
| Memory | `example_memory` | `test_memory.cpp`、`test_gapfill.cpp` |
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
