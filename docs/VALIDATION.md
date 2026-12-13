# liblsx v0.8.4 正式版｜整合验证记录

测试平台：Linux x86_64，Debian 13，GCC 14.2，C++17，Release，Boost.Beast 1.83（仅 WebSocket 构建），未启用 OpenMP。以[整改对照](REMEDIATION.md)核对 18 份报告的 119 个不同编号。以下只记本次整合结果，不沿用候选版数字。

## 结果

| 项目 | 验证结论 |
|---|---|
| WebSocket ON，静态 + 动态库 | CTest 注册 57 项，明确排除广播和组播 2 项，执行范围 55 项：42 通过、13 跳过、0 失败。库测试和模块示例默认链接静态版本。 |
| WebSocket OFF，仅动态库 | CTest 注册 55 项，排除同两项，执行范围 53 项：40 通过、13 跳过、0 失败。离线安装后未导出 WebSocket 头文件。 |
| 核心测试用例 | 两种配置各有 404 通过、12 跳过、0 失败；另有 2 项局域网测试未运行。404 包含通用深度用例 382、常规传输 19、IPC 3。 |
| WebSocket 专项 | 7/7 通过。启用时共 411 个测试用例通过；不是 411 个 CTest 入口。 |
| 可运行示例 | ON 下 18 通过、1 跳过，OFF 下 17 通过、1 跳过；示例映射索引核对 19 个入口。 |
| 交接时序回归 | 第二次整合验证曾出现 `Udp.CloseDuringReadAndReopen` 超时。旧用例凭 30 ms 假定工作线程已启动，又在收回任务前重开套接字，存在等待到新会话的可能。用例改为显式启动信号、关闭、等待原任务返回、重开，保留 1 秒等待上限。静态和动态版本各连续 30 次通过，随后两套回归通过。此验证不保证未同步调用可识别自己所属的会话。 |
| WebSocket 独立互通 | Python websockets 16.0 和 C++ 服务端/客户端分别在本机回环交互，覆盖文本、二进制、分片、Ping/Pong、关闭。非浏览器或公网验证。 |
| 协议微基准 | 7 场景均通过帧数与内容断言；[复现方法](../benchmarks/README.md)中的第二候选版历史耗时不作为本版性能承诺。 |
| 动态库与入门示例 | ELF SONAME 为 `liblsx.so.2`、`liblsx_websocket.so.1`。独立安装的动态核心库由 quickstart 验证，输出 `sample_rate_hz=1000`。打包脚本还要求 WebSocket 专项、回显示例和 4 个独立 SDK 消费端全部实际通过才出包。 |

**统计口径：** CTest 把通用专项和 WebSocket 专项分别分组执行，网络/IPC 逐项注册，示例各自注册。两套配置复用了相同用例，勿跨表或跨配置累加。覆盖项与源文件见[覆盖清单](coverage/README.md)。

## 限制与放行建议

- 12 个依赖 AF_UNIX 监听的 IPC 用例和 IPC 示例因系统不允许建立监听而跳过（EPERM），并非验证成功。部署 IPC 前，在允许 Unix 域套接字的 Linux 主机执行 `ctest -V -R '^(lsx_IpcSocket[.]|example_ipc$)'`；不得有意外跳过。socketpair 相关总线模拟与 AF_UNIX 文件系统监听不同。
- 广播和组播会主动向测试网段发包，本轮不运行。若部署需要，请在有权限的隔离网络按[传输验证清单](coverage/transport.md)复测。
- I²C/SPI 通过注入文件描述符和事务模拟检查；寄存器工具使用替身；串口使用伪终端。上述验证不等同于真实板卡、电气时序、GPIO、物理内存或驱动实测。ARM32、ARM64、Windows/MSVC、大端和其他 POSIX 平台未验收。
- 单文件日志严格保留末 N 行仍有窗口重写成本。CRC 表尺寸与吞吐需要真实目标板测量。若依赖这些特性，请按实际存储、采样率、编译与链接参数评估。

## 可复现的本机回归

从解压后的源码根目录运行。若 Boost 非系统路径，第一条配置命令追加 `-DLSX_WEBSOCKET_BOOST_INCLUDE_DIR=/path/to/boost/include`。

```sh
cmake -S . -B build/on -DTARGET_TYPE=both -DCMAKE_BUILD_TYPE=Release \
  -DENABLE_WEBSOCKET=ON -DENABLE_TESTS=ON -DBUILD_EXAMPLES=ON
cmake -S . -B build/off -DTARGET_TYPE=shared -DCMAKE_BUILD_TYPE=Release \
  -DENABLE_WEBSOCKET=OFF -DENABLE_TESTS=ON -DBUILD_EXAMPLES=ON
cmake -P cmake/check-example-index.cmake
for d in build/on build/off; do
  cmake --build "$d" --config Release --parallel 2 || exit 1
  (cd "$d" && ctest -C Release -V -E 'BroadcastSendSucceeds|MulticastJoinAndSend') || exit 1
done
```

首次使用详见[最小入门工程](../examples/quickstart/README.md)。使用 SDK 而非完整源码时，按“已有 SDK：直接链接”操作；打包和版本升级说明见 [RELEASE.md](../RELEASE.md)。
