# liblsx 0.9.0｜从第一个程序开始

先选目标：**只集成一个库**看[独立 quickstart](../examples/quickstart/README.md)；**学习每个功能**用下表；**串口、网口收包**先跑[固定容量接收与字节序](Embedded/README.md)；**交叉编译或 Windows**看[平台指南](Platforms/README.md)。

## 第一次运行（Linux，CMake 3.15+、C++17 编译器、Make 或 Ninja）

下面从有 `CMakeLists.txt` 的项目根目录开始，所有中间文件只写入 `build/check`。首次只构建无设备依赖的小例子：

```sh
cmake -S . -B build/check -DCMAKE_BUILD_TYPE=Release -DTARGET_TYPE=both -DENABLE_TESTS=ON -DBUILD_EXAMPLES=ON
cmake --build build/check --target example_embedded --parallel 2
(cd build/check && ctest -V -R '^example_embedded$')
```

看到 `length=4 sample=0x12345678` 和 `Passed` 即可。再运行完整软件验收：

```sh
cmake --build build/check --target example_check --parallel 2
(cd build/check && ctest -N)
```

普通测试不主动发送局域网广播或组播。`Skipped` 表示前置条件不具备，**不是通过**。CTest 条目可能聚合多个断言；查看单条可用 `./build/check/x86/bin/lsx_tests ByteRing.DeterministicReferenceModel`。需要动态链接验证时，新建另一个构建目录并改成 `-DTARGET_TYPE=shared`。

## 查找功能

| 我要做什么 | 详细说明 | 可直接打开的 C++ 源码 |
|---|---|---|
| 把耗时工作移出主线程 | [Thread](Thread/LIBLSX%20%E5%B7%A5%E5%85%B7%E5%BA%93%20Thread%20%E6%A8%A1%E5%9D%97%20%E4%BD%BF%E7%94%A8%E8%AF%B4%E6%98%8E%E6%96%87%E6%A1%A3.md) | [演示](../examples/example_thread.cpp) / [测试](../examples/test_thread.cpp) |
| 在两个通信端之间传送字节 | [DataTransfer](DataTransfer/LIBLSX%20%E5%B7%A5%E5%85%B7%E5%BA%93%20DataTransfer%20%E6%A8%A1%E5%9D%97%20%E4%BD%BF%E7%94%A8%E8%AF%B4%E6%98%8E%E6%96%87%E6%A1%A3.md) | [演示](../examples/example_datatransfer.cpp) / [测试](../examples/test_datatransfer.cpp) |
| 选择字节缓存、消息队列或共享内存 | [MemoryManagement](MemoryManagement/LIBLSX%20%E5%B7%A5%E5%85%B7%E5%BA%93%20Memory%20%E6%A8%A1%E5%9D%97%E4%BD%BF%E7%94%A8%E8%AF%B4%E6%98%8E.md) | [演示](../examples/example_memory.cpp) / [测试](../examples/test_memory.cpp) |
| 让多个线程安全修改同一份数据 | [LockManager](LockManager/LIBLSX%20%E5%B7%A5%E5%85%B7%E5%BA%93%20LockManager%20%E6%A8%A1%E5%9D%97%E4%BD%BF%E7%94%A8%E8%AF%B4%E6%98%8E.md) | [演示](../examples/example_lock.cpp) / [测试](../examples/test_lock.cpp) |
| 给设备保留可追溯日志 | [Logger](Logger/LSX_LIB%E5%B7%A5%E5%85%B7%E5%BA%93Logger%20%E6%A8%A1%E5%9D%97%E4%BD%BF%E7%94%A8%E8%AF%B4%E6%98%8E.md) | [演示](../examples/example_logger.cpp) / [测试](../examples/test_logger.cpp) |
| 周期采样、延迟动作和超时判断 | [Timer](Timer/LIBLSX%20%E5%B7%A5%E5%85%B7%E5%BA%93%20Timer%20%E6%A8%A1%E5%9D%97%E4%BD%BF%E7%94%A8%E8%AF%B4%E6%98%8E.md) | [演示](../examples/example_timer.cpp) / [测试](../examples/test_timer.cpp) |
| 解耦设备状态更新与界面或日志 | [EventBus](EventBus/LIBLSX%20%E5%B7%A5%E5%85%B7%E5%BA%93%20EventBus%20%E6%A8%A1%E5%9D%97%E4%BD%BF%E7%94%A8%E8%AF%B4%E6%98%8E.md) | [演示](../examples/example_eventbus.cpp) / [测试](../examples/test_eventbus.cpp) |
| 把结构化数据变成稳定的字节协议 | [Serialize](Serialize/LIBLSX%20%E5%B7%A5%E5%85%B7%E5%BA%93%20Serialize%20%E6%A8%A1%E5%9D%97%E4%BD%BF%E7%94%A8%E8%AF%B4%E6%98%8E.md) | [演示](../examples/example_serialize.cpp) / [测试](../examples/test_serialize.cpp) |
| 同一台 POSIX 设备上的进程间收发 | [IPC](IPC/LIBLSX%20%E5%B7%A5%E5%85%B7%E5%BA%93%20IPC%20%E6%A8%A1%E5%9D%97%E4%BD%BF%E7%94%A8%E8%AF%B4%E6%98%8E.md) | [演示](../examples/example_ipc.cpp) / [测试](../examples/test_ipc.cpp) |
| 显式处理成功值与错误值 | [Result](Result/LIBLSX%20%E5%B7%A5%E5%85%B7%E5%BA%93%20Result%20%E6%A8%A1%E5%9D%97%E4%BD%BF%E7%94%A8%E8%AF%B4%E6%98%8E.md) | [演示](../examples/example_result.cpp) / [测试](../examples/test_result.cpp) |
| 在 Linux 板上访问 I²C/SPI | [Bus](Bus/LIBLSX%20%E5%B7%A5%E5%85%B7%E5%BA%93%20Bus%20%E6%A8%A1%E5%9D%97%E4%BD%BF%E7%94%A8%E8%AF%B4%E6%98%8E.md) | [演示](../examples/example_bus.cpp) / [测试](../examples/test_bus.cpp) |
| 从串口或 TCP 字节流恢复完整消息 | [Protocol](Protocol/LIBLSX%20%E5%B7%A5%E5%85%B7%E5%BA%93%20Protocol%20%E6%A8%A1%E5%9D%97%E4%BD%BF%E7%94%A8%E8%AF%B4%E6%98%8E.md) | [演示](../examples/example_protocol.cpp) / [测试](../examples/test_protocol.cpp) |
| 按协议检查数据在传输中是否改变 | [Checksum](Checksum/LIBLSX%20%E5%B7%A5%E5%85%B7%E5%BA%93%20Checksum%20%E6%A8%A1%E5%9D%97%E4%BD%BF%E7%94%A8%E8%AF%B4%E6%98%8E.md) | [演示](../examples/example_checksum.cpp) / [测试](../examples/test_checksum.cpp) |
| 识别摘要、消息认证与编码的区别 | [Crypto](Crypto/LIBLSX%20%E5%B7%A5%E5%85%B7%E5%BA%93%20Crypto%20%E6%A8%A1%E5%9D%97%E4%BD%BF%E7%94%A8%E8%AF%B4%E6%98%8E.md) | [演示](../examples/example_crypto.cpp) / [测试](../examples/test_crypto.cpp) |
| 减少日志或传感器批量数据的传输体积 | [Compress](Compress/LIBLSX%20%E5%B7%A5%E5%85%B7%E5%BA%93%20Compress%20%E6%A8%A1%E5%9D%97%E4%BD%BF%E7%94%A8%E8%AF%B4%E6%98%8E.md) | [演示](../examples/example_compress.cpp) / [测试](../examples/test_compress.cpp) |
| 从 INI 读取设备参数并响应变更 | [Config](Config/LIBLSX%20%E5%B7%A5%E5%85%B7%E5%BA%93%20ConfigStore%20%E6%A8%A1%E5%9D%97%E4%BD%BF%E7%94%A8%E8%AF%B4%E6%98%8E.md) | [演示](../examples/example_config.cpp) / [测试](../examples/test_config.cpp) |
| 管理设备启动、运行和故障恢复 | [StateMachine](StateMachine/LIBLSX%20%E5%B7%A5%E5%85%B7%E5%BA%93%20StateMachine%20%E6%A8%A1%E5%9D%97%E4%BD%BF%E7%94%A8%E8%AF%B4%E6%98%8E.md) | [演示](../examples/example_statemachine.cpp) / [测试](../examples/test_statemachine.cpp) |
| 把采集线程与处理线程隔开 | [Channel](Channel/README.md) | [演示](../examples/example_channel.cpp) / [测试](../examples/test_channel.cpp) |
| 独立 WebSocket 客户端和服务端 | [DataTransfer 补充](../docs/WebSocket.md) | [演示](../examples/example_websocket.cpp) / [测试](../examples/test_websocket.cpp) |
| 固定内存缓存与字节序 | [Embedded](Embedded/README.md) | [演示](../examples/example_embedded.cpp) / [测试](../examples/test_embedded.cpp) |
| SQLite、配置服务、HTTP 与 JSON | [可选组件](Optional/README.md) | [数据库](../examples/optional/sqlite_regression.cpp) / [配置服务](../examples/optional/config_server_regression.cpp) |

## 找不到程序或无法运行？

1. `No tests were found`：确认没有进入错误目录，配置时打开 `-DBUILD_EXAMPLES=ON`，先用 `ctest -N` 检查名称，不以空选择的退出码判定成功。
2. `No such file` 或 DLL 缺失：先检查[输出标签、生成器与目标位数](Platforms/README.md)。ARM 程序不能直接在 x86 主机运行；Windows 的 DLL 要与程序同目录或在 PATH 中。
3. 配置时找不到编译器：工具链文件须在**首次配置**时指定。换编译器、架构或 sysroot 必须换构建目录。
4. 编译进程被系统终止：嵌入式主板上先改为 `--parallel 1`；只部署库时关闭示例与测试，静态或动态二选一。不要直接复制其他机器上的 C++ 运行库。

[按功能核对测试](../docs/coverage/README.md) · [断言索引](../examples/TEST_CASES.md) · [更新与兼容性](../RELEASE.md)
