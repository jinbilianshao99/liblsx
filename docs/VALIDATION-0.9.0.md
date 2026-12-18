# liblsx 0.9.0｜源码审查、迭代与执行报告

**结论：**修复 4 组核心行为，新增 2 个无需堆分配的嵌入式组件。Linux 的 x86-64、i686、ARM32、ARM64 以及 Windows 的 x86、x64、ARM32、ARM64 均构建出静态库、动态库与各自可用的测试程序。Linux x86-64 原生执行，其他三个 Linux 目标经 QEMU 用户态执行；**Windows 仅交叉编译和链接，未做原生运行或真实板卡验收**。

版本基线：[master 的 c5c66f7c9e2907b6187efcf4cf02ced53bd7deb6](https://github.com/jinbilianshao99/liblsx/tree/c5c66f7c9e2907b6187efcf4cf02ced53bd7deb6)（0.8.5）。本轮为源码工作版本，不是远端发布；未推送仓库或触发远程 CI。以下路径相对交付的源码根。排查围绕公开行为、接口与可移植性、依赖及测试完整性，不是对每一行或第三方实现的独立审计。

## 1. 怎样开始

完整包保留仓库原有资产；精简包只省略 `Include/SQL/SQLite3/sqlite3-*` 三套预置目录和 `Include/Http/WebToCppConverter` 旧可执行文件，总计 31 个文件、121,449,698 字节，列表与原文件哈希在 `docs/COMPACT-OMISSIONS.md`。两种包均保留核心源码、`SQLiteDB.h`、HTTP、JSON、ConfigServer、测试和文档。已有干净基线可直接打补丁，**源码包和补丁选一种，不要叠加**：

```sh
git rev-parse HEAD
git apply --check /path/to/liblsx-0.9.0-from-c5c66f7.patch
git apply /path/to/liblsx-0.9.0-from-c5c66f7.patch
```

在有 `CMakeLists.txt` 的源码根执行：

```sh
cmake -S . -B build/check -DCMAKE_BUILD_TYPE=Release -DTARGET_TYPE=both -DENABLE_TESTS=ON -DBUILD_EXAMPLES=ON
cmake --build build/check --target example_check --parallel 2
./build/check/x86/bin/example_embedded
./build/check/x86/bin/lsx_tests --list
```

预期新示例输出 `length=4 sample=0x12345678`。上述路径以 Linux x86 单配置生成器为例。使用 `-DTARGET_TYPE=shared` 时换新构建目录；可选数据库测试另加 `-DLSX_TEST_SQLITE=ON` 并提供目标 SQLite 库。入门请读 `example/README.md`，平台和交叉工具链见 `example/Platforms/README.md`，接收与字节序见 `example/Embedded/README.md`。

## 2. 审查发现与处理

| 问题及影响 | 修改位置与方案 | 验证 |
|---|---|---|
| 满容量但未终止的帧使后续帧丢失首字节；Qt 的 emit 宏与私有函数名冲突 | `src/Protocol/FrameParser.cpp:39,111,174`：先拒绝前帧，再将当前字节参与同步；更名 finishFrame。短帧尾批量路径只跳过确定不是分隔符前缀的连续载荷，状态边界仍走标量实现 | `examples/test_protocol.cpp:449,471`；26 组测试通过。360 种帧头、帧尾、容量、分块组合逐块对照回调、接受/拒绝数和剩余长度；普通及转义首字节均验证 |
| ConfigStore 的 `a=b` 键写出后被解析为另一键值 | `Include/Config/ConfigStore.h:136,196`，`src/Config/ConfigStore.cpp:209,422`：新增 validName；不可无损写入的名称在修改前拒绝 | `examples/test_configstore.cpp:563`；非法键不会变更绑定值或触发回调。名称中不允许等号，值中可以。旧文件不自动猜测或改写 |
| GPIO 读取失败与真实低电平均返回 false | `Include/Config/GpioConfig/GPIOReader.h:78`：新增 tryReadGPIOState(bool&)，失败不改输出；保留旧接口 | `examples/test_config.cpp:164` 模拟高、低、损坏、文件丢失与初始化失败；未接触实体 GPIO |
| Buffer 超限扩容、短操作及重叠区间含义不清 | `src/MemoryManagement/Buffer.cpp:36,94,119`：超过容器上限提前失败，重叠搬移使用 memmove；保留短操作契约及扩容零填充 | `examples/test_memory.cpp:503` 等，验证超界、原数据不变、重叠搬移、未写区不变 |
| 非 ASCII 字节传给 tolower 的参数类型不当；串口说明与实现不符 | `Include/Config/INIconfig/INIReader.h:744,765` 先转 unsigned char；对照 `src/DataTransfer/SerialPort.cpp:40,280–281`，文档改为非阻塞 fd、poll、VMIN=1、VTIME=0 | UTF-8 名称、ASCII 大小写、流回调与错误行号；Linux 伪终端测试不代替设备实测 |
| 测试把操作系统调度当作计时误差，队列计数断言未观察真实消费 | `examples/test_timer.cpp:290` 使用前后时间读数夹逼；`examples/test_gapfill.cpp` 逐个检查 500 个元素和顺序，临时文件按用例隔离 | ARM32 刷新曾有 1 个 5ms 两次采样差断言失败；调整断言后 25 轮双用例复测、全矩阵最终复跑均无该失败 |

**升级事项**：非空指针 `bind` 或 `set` 收到无效键名会抛 `std::invalid_argument`，旧调用方请提前使用 `ConfigStore::validName`。`hanError()` 仅代表初始化状态。批量 feed 的实现由头文件移入库内；不要混用不同版本头和库。公开对象未新增字段，维持 SONAME `liblsx.so.3`，未进行全量 ABI 认证。详见 `RELEASE.md`。

## 3. 轻量化与平台

- `Include/MemoryManagement/ByteRing.h:14`：固定 N 个数据字节加两个位置计数，非二次幂容量可用，不覆盖未读内容；支持部分操作、整块成败、peek、discard、clear。不加锁，不宣称中断安全。
- `Include/Serialize/Endian.h:45–66`：用字节操作在未对齐地址读写 8/16/32/64 位无符号整数，显式大小端，短缓冲失败不改变目标。`examples/test_embedded.cpp` 包含 12,000 步确定性模型对照与已知向量。两个新头以 C++17、`-fno-exceptions -fno-rtti` 独立编译运行，无需链接 liblsx。
- 保留默认双库、OpenMP 关闭、演示和测试关闭的构建方式。无新第三方运行时依赖；SQLite 仅显式开启。`CMakeLists.txt:18–53` 根据架构和指针位数选择输出标签，通过编译链接探针按需选择系统 atomic。Linux x86-64 动态依赖检查仅见 libstdc++、libgcc_s、libc 与系统加载器。
- 同一 GCC 14.2 Release 未剥离产物：静态库 1,110,984 → 1,111,544 字节（+560）；动态库 703,296 → 703,280 字节（−16）。这是文件体积，不是运行内存、固件体积或所有平台数值。预装的 SQLite 二进制不参与默认构建。
- 增加可覆盖的 `toolchains/i686.cmake`、`mingw.cmake`、`llvm-mingw.cmake`，修订 ARM32/64 的前缀、查找根与 try_compile 传递。默认 `x86` 标签不代表位数。Windows 上保留可移植的配置、日志、共享内存、网络和嵌入式测试，不再整组剔除；不构建 Linux Bus 和 POSIX IPC。

## 4. 最终测试记录

环境：2026-12-17，Linux x86-64，CMake 3.31.10、GCC 14.2.0、Release、OpenMP OFF。下表为排除 2 个主动 LAN 测试后的 **CTest 条目**。条目可能聚合多项测试，不能与单项用例相加；“跳过”不是通过。

| 目标及工具链 | 实际执行方式 | 通过 / 失败 / 跳过 |
|---|---|---|
| 0.8.5 Linux x86-64（基线） | 静态链接，原生 | 46 / 0 / 17，合计 63 |
| 0.9.0 Linux x86-64，双库 | 静态链接，原生 | 47 / 0 / 17，合计 64 |
| Linux x86-64，仅动态库，SQLite 3.46.1 | 动态链接，原生，含 2 个可选程序 | 49 / 0 / 17，合计 66 |
| Linux i686、ARMv7 hard-float、AArch64，GNU 14.2 | 各编出静动态库；QEMU user 10.0.13，静态链接测试 | 每个目标 47 / 0 / 17，合计各 64 |
| Windows i686、x86-64，MinGW-w64 GCC 14 POSIX | 静态库、DLL、导入库、测试与示例编译链接 | 仅构建，未运行 |
| Windows ARMv7、ARM64，LLVM-MinGW 20261215 / Clang 23.1.8 UCRT | 静态库、DLL、导入库、测试与示例编译链接 | 仅构建，未运行 |

- 直接执行 `lsx_tests`，Linux x86-64 静态/动态两种各编入 **491 条，473 通过、0 失败、18 跳过**。18 跳过为 16 个 AF_UNIX 会话与 2 个须显式授权的 LAN 发包用例。上表 17 个 CTest 跳过为同样的 16 个会话和另 1 个 IPC 演示，AF_UNIX 绑定被运行环境拒绝。没有将跳过项目计算为通过。
- `examples/TEST_CASES.md` 包含所有条件分支的 492 个不同测试名（含 Windows 专项），不代表单平台运行数。20 个演示、25 个断言源文件与索引通过一致性检查，`tests/` 旧入口仍可直接构建。完整运行记录见 `docs/validation-0.9.0/ctest.tsv`、`linux-cases.tsv`。
- SQLite 用例 SQL-01 至 SQL-05（隔离、锁冲突、清表、分页、元数据/删表）与配置服务 CFGS-01/02（回环临时端口、冲突、变更、通知、停止）实际通过。两个程序仅在开启选项的 Linux x86-64 动态构建执行，不代表第三方 HTTP、JSON、SQLite 所有 API 或浏览器页面均已测试。
- 静态优先与仅动态的已安装 SDK 都由独立 quickstart 项目链接并执行通过。独立 SDK 打包检查也已通过：无 Git 目录的清单构建、排除无关标记、安装消费者以及独立 miniz 的两种链接顺序。构建开关切换、错误平台拦截、EventBus 文档示例、Result 四个预期编译拒绝用例及 Crypto 头文件隔离检查通过。`example/` 的各模块含操作顺序、可见结果与常见错误；`examples/` 的演示与测试是可执行实现。

## 5. 性能复测

Intel Xeon Platinum 8573C 的共享 Linux 云主机，固定逻辑 CPU 3；GCC 14.2，`-std=c++17 -O3 -DNDEBUG`，两版本各用自己的源码和头文件。每场景约 2 MiB，先预热 2 次再测 9 次，取中位数；新旧程序交替先后测 6 对，对 6 个中位数再取中位数。每次均校验帧内容、数量、校验和与状态，7 个场景的输入字节、帧数和总和一致。**负数表示单位处理耗时降低**，不是端到端吞吐量。逐轮数据在 `benchmarks/results/0.9.0/`，复现命令见 `benchmarks/README.md`。

| 场景 | 0.8.5 ns/B | 0.9.0 ns/B | 相对差 | 单对差值范围 |
|---|---:|---:|---:|---:|
| crlf32_frame | 4.4379 | 1.8807 | -57.62% | -65.84% 至 -47.83% |
| crlf32_bulk | 4.5887 | 1.6691 | -63.62% | -67.41% 至 -58.65% |
| crlf1024_bulk | 3.8404 | 0.2618 | -93.18% | -93.53% 至 -92.39% |
| lf64_bulk | 4.3833 | 0.7554 | -82.77% | -85.27% 至 -77.67% |
| escaped_bulk | 4.8664 | 4.6526 | -4.39% | -30.51% 至 4.32% |
| frequent_lf_bulk | 9.6326 | 0.8871 | -90.79% | -91.8% 至 -89.92% |
| length16_bulk | 5.9741 | 5.3997 | -9.61% | -13.35% 至 9.64% |

普通 1/2 字节分隔符的 5 组场景在 6 对中均降低耗时。转义与长度模式仍走标量路径，区间跨零，**不声称稳定加速**。固定环形队列容量 1021，在 x86-64 上对象大小 1040 字节。一次写、读、字节序与核验合计：8 字节 13.28 ns、32 字节 19.319 ns、256 字节 121.04 ns（6 次各 9 个样本的中位数）。上述数字不替代目标板或真实串口、存储、网络吞吐。

## 6. 明确未验收范围

1. Windows 已检查四个目标 PE/链接产物；Wine 10 启动最小探针时初始化失败，未将其计为运行通过。MSVC、Windows ARM32 的目标系统兼容性、COM、Winsock、Windows 共享内存和 DLL 实际加载待真机验证。
2. Linux ARM 与 i686 为用户态模拟，并非目标板。旧版 Linaro 7.5、目标根文件系统、真实串口、SPI/I²C 时序、GPIO 电气状态、BRAM 和寄存器访问需在授权设备验证。完整库不承诺裸机支持。
3. AF_UNIX 会话须在允许 Unix 域套接字的 Linux 系统重跑；广播、组播仅在获准的隔离局域网启用。未进行公网、长时间压力、断电持久性与跨进程崩溃注入验收。
4. `docs/coverage/README.md` 是公开功能组与断言对应关系，**不是 100% 语句、分支、参数组合或全部硬件验证证明**。保留已有平台专用接口，而不是用空实现伪造跨平台支持。
