# liblsx v0.8.5｜验收记录

审查和修订的基线是 v0.8.4（`158a5582f10b2ee1587c23fe57c75f1743ad4532`）。[逐项对照](REMEDIATION-0.8.5.md) 列出一一对应的 58 项变化。下文是对同一版源码的整合验证，不用模块级重复测试累加结果。

## 2026-12-14 发布前本地复验

在 Manjaro Linux x86-64 上复核源码包，保留仓库中可选 SQLite 的平台文件。安装后验证工程明确使用 C++17，MinGW DLL 排除私有 miniz 符号，固定宽度字段截断测试覆盖每种缺失长度。

- Release 静态链接和动态链接各运行 63 个本地 CTest 入口及 2 个隔离网络入口。每种配置通过 479 个底层用例和 19 个示例。原先跳过的 16 个 IPC 用例及 IPC 示例通过。广播和组播使用独立网络命名空间内的虚拟网卡，仅验证发送和入组。
- Chromium 通过本机 WebSocket 服务完成文本收发。SQLite 3.54.1 的独立 SQLiteDB 和 ConfigServer 回归通过。构建参数、安装包清单、私有符号隔离、示例索引、EventBus 文档与 Result 数组编译诊断检查通过。
- 四套 SDK 各以静态和动态方式运行 Crypto 与 WebSocket 示例。Linux x86-64 原生运行，ARMv7 hard-float 和 AArch64 使用 QEMU 用户态，Windows x86-64 使用 Wine。ARM 板卡、原生 Windows、实体串口、I²C/SPI 波形和物理局域网仍需对应设备验证。

## 源码包原始验证环境与测试范围

- Debian 13 x86_64，GCC 14.2，C++17，CMake 4.5.1，Ninja；Release，OpenMP 关闭。使用 `TARGET_TYPE=both`（普通测试链接静态库）和独立的 `TARGET_TYPE=shared`（查验测试程序的动态依赖）。
- 常规运行以 `ctest -LE '^lan$'` 排除两条广播、组播测试。不设置 LAN 专项环境变量，也不运行示例的 `--group-send`。普通 TCP、UDP、WebSocket 与可选 ConfigServer 均只使用本机回环。
- 16 个 IPC 用例和 1 个 IPC 示例涉及的 AF_UNIX 监听被环境拒绝（EPERM），应计为跳过。IPC 中不需要监听的用例仍可运行；模拟单独验证了唤醒和等待逻辑，不能替代真的会话。
- 串口以 POSIX 伪终端验证；Windows COM 与清理失败分支使用替身，不等同原生 Windows。总线使用注入 fd 和记录桩，不保证设备时序。未做真实板卡、Windows、ARM、实际浏览器或真实局域网测试，也不宣称历史运行库兼容性。

## 整合结果

| 项目 | 实际结果 |
|---|---|
| `both` 与 `shared` | 各注册 65 个 CTest 入口。排除 2 个 LAN 项后，每种配置 46 通过、17 跳过、0 失败。 |
| 底层测试 | 每种配置 461 通过、16 跳过、0 失败。461 中包括通用测试 426、WebSocket 9、DataTransfer 23、无需监听的 IPC 3。底层统计不再叠加到 CTest。 |
| 示例 | 每种配置 18 通过、1 跳过（IPC）。示例索引核对 19 个映射，只代表文件与索引一致。 |
| 可选组件 | 使用 SQLite 3.46.1 分别运行 SQLiteDB 和 ConfigServer 独立程序，两者均通过。没有将它们计入核心测试，也未使用仓库预编译二进制。 |
| 独立编译检查 | EventBus 手册的两段示例通过；4 个 Result 原生数组用法按预期得到编译诊断；Crypto 同名头隔离检查、CTest 清单刷新及平台参数预检通过。 |

## 如何复查

```sh
cmake -P cmake/check-example-index.cmake
for type in both shared; do
    d="build/verify-$type"
    cmake -S . -B "$d" -DTARGET_TYPE="$type" -DCMAKE_BUILD_TYPE=Release \
      -DENABLE_TESTS=ON -DBUILD_EXAMPLES=ON || exit 1
    cmake --build "$d" --config Release --parallel 2 || exit 1
    (cd "$d" && ctest -C Release -V -LE '^lan$') || exit 1
done
```

若本机支持 AF_UNIX 和 fork，请另核对 IPC 真实会话无意外跳过。若使用可选 SQLiteDB 和 ConfigServer，请按[可选组件说明](../tests/optional/README.md)独立验证。SDK 在新前缀解压，优先用[快速开始程序](../examples/quickstart/README.md)验证实际链接环境。
