# liblsx v0.8.4 unified｜整合验证记录

测试平台：Linux x86_64，Debian 13，GCC 14.2，C++17，Release，未启用 OpenMP。WebSocket 已并入 DataTransfer，以下均为不带任何 WebSocket 配置参数的普通构建。原正式版 119 个审查编号的历史处理情况见[整改对照](REMEDIATION.md)。

## 结果

| 项目 | 验证结论 |
|---|---|
| 普通构建 | `static`、`shared`、`both` 各注册 57 个 CTest 入口。排除广播和组播 2 项后，每套 42 通过、13 跳过、0 失败。`both` 的测试优先链接静态库。 |
| 单元与集成测试 | 每套共 413 个用例通过、12 个跳过、0 失败，另有 2 项未运行。通过项为通用深度用例 382、常规传输 19、IPC 3、WebSocket 9。所有测试共用 `lsx_tests`，不另编译 WebSocket 测试程序。 |
| WebSocket 专项 | 9/9 通过，含 125/126、65535/65536 字节长度边界、会话移动、关闭监听后继续收发与服务端发起关闭。 |
| 可运行示例 | 每套 18 通过、1 跳过；示例映射索引核对 19 个入口。 |
| 原 v0.8.4 的交接时序回归（历史记录） | 第二次整合验证曾出现 `Udp.CloseDuringReadAndReopen` 超时。旧用例凭 30 ms 假定工作线程已启动，又在收回任务前重开套接字，存在等待到新会话的可能。用例改为显式启动信号、关闭、等待原任务返回、重开，保留 1 秒等待上限。静态和动态版本各连续 30 次通过，随后两套回归通过。此验证不保证未同步调用可识别自己所属的会话。 |
| WebSocket 独立互通 | Python websockets 16.0 和 C++ 服务端/客户端分别在 IPv4、IPv6 回环交互，覆盖文本、二进制、分片、Ping/Pong、带中文原因的关闭。Python 仅作独立测试对端，不是构建、运行或内置测试的依赖。未验证浏览器、公网或完整的协议一致性测试套件。 |
| 原 v0.8.4 协议微基准（历史记录） | 7 场景均通过帧数与内容断言；[复现方法](../benchmarks/README.md)中的第二候选版历史耗时不作为本版性能承诺。 |
| 链接与安装 | `liblsx.a`、`liblsx.so.2` 均包含 WebSocket。将 WebSocket 和 Crypto 一起用于同一程序，仅链接 `lsx::static` 或 `lsx::shared` 即可。打包脚本要求 WebSocket 专项、回显示例和 4 个独立 SDK 消费端全部实际通过才出包。 |

**统计口径：** CTest 把通用专项和 WebSocket 专项分别分组执行，网络/IPC 逐项注册，示例各自注册。各配置复用了相同用例，勿跨表或跨配置累加。覆盖项与源文件见[覆盖清单](coverage/README.md)。

## 依赖核对

- 编译器默认搜索目录没有 Boost。额外搜索目录中放入会直接报错的旧后端入口头文件，避免无意回退。
- 已核查编译依赖、缓存、导出项和 ELF 直接依赖；没有 Boost、WebSocket 功能宏或独立 WebSocket 库。`liblsx.so.2` 是此次 Linux 动态库的 SONAME，`liblsx.so` 和 `liblsx.so.2` 都指向同一个版本文件。
- 与上一版 noboost 比较，WebSocket 公开头和兼容头未变。原核心库不含 WebSocket 实现，不能因 SONAME 相同就混用；请使用新安装前缀，重新链接应用及插件。具体迁移方法见 [RELEASE.md](../RELEASE.md)。

## 限制与放行建议

- 12 个依赖 AF_UNIX 监听的 IPC 用例和 IPC 示例因系统不允许建立监听而跳过（EPERM），并非验证成功。部署 IPC 前，在允许 Unix 域套接字的 Linux 主机执行 `ctest -V -R '^(lsx_IpcSocket[.]|example_ipc$)'`；不得有意外跳过。socketpair 相关总线模拟与 AF_UNIX 文件系统监听不同。
- 广播和组播会主动向测试网段发包，本轮不运行。若部署需要，请在有权限的隔离网络按[传输验证清单](coverage/transport.md)复测。
- I²C/SPI 通过注入文件描述符和事务模拟检查；寄存器工具使用替身；串口使用伪终端。上述验证不等同于真实板卡、电气时序、GPIO、物理内存或驱动实测。ARM32、ARM64、Windows/MSVC、大端和其他 POSIX 平台未验收。
- 单文件日志严格保留末 N 行仍有窗口重写成本。CRC 表尺寸与吞吐需要真实目标板测量。若依赖这些特性，请按实际存储、采样率、编译与链接参数评估。

## 可复现的本机回归

从解压后的源码根目录运行，使用空构建目录，不需要设置第三方头文件路径。

```sh
cmake -P cmake/check-example-index.cmake
for type in static shared both; do
  d="build/$type"
  cmake -S . -B "$d" -DTARGET_TYPE="$type" -DCMAKE_BUILD_TYPE=Release \
    -DENABLE_TESTS=ON -DBUILD_EXAMPLES=ON || exit 1
  cmake --build "$d" --config Release --parallel 2 || exit 1
  (cd "$d" && ctest -C Release -V -E 'BroadcastSendSucceeds|MulticastJoinAndSend') || exit 1
done
```

如只想验证 WebSocket，在上面任一构建目录执行 `ctest -C Release -V -R '^(lsx_websocket_tests|example_websocket)$'`。这是按名称筛选测试，不改变编译内容。

首次使用详见[最小入门工程](../examples/quickstart/README.md)。使用 SDK 而非完整源码时，按“已有 SDK：直接链接”操作；打包和版本升级说明见 [RELEASE.md](../RELEASE.md)。
