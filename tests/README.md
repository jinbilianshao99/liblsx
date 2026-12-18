# LIBLSX 深度测试套件使用说明

## 概述

`examples/test_*.cpp` 存放所有模块的实际断言；`tests/` 是 LIBLSX 的**自包含深度测试套件**：零第三方依赖、无 GoogleTest/Catch2，由库内自带的极简测试框架驱动。覆盖 18 个模块；WebSocket 专项由同一 `lsx_tests` 可执行文件按名称筛选，编译与执行数量以本地目标为准。测试框架不依赖外部测试库；WebSocket 的实现和专项测试也不要求安装第三方库。

| 文件 | 职责 |
|------|------|
| test_framework.h | 测试框架：注册宏、断言宏、运行入口 |
| test_main.cpp | main()：运行全部或按源文件筛选用例 |
| test_*.cpp | 兼容入口，转入 [examples/ 的实际断言](../examples/TEST_CASES.md)，不要同时编译两份 |
| CMakeLists.txt | 构建目标 lsx_tests + CTest 注册 + run_tests 自定义目标 |
| README.md | 本文档 |

## 快速运行

### 标准方式（推荐）

    mkdir -p build && cd build
    cmake .. -DCOMPILER_TARGET=x86 -DTARGET_TYPE=both -DENABLE_TESTS=ON
    make -j
    ctest --output-on-failure

### 直接运行可执行文件

    ./x86/bin/lsx_tests --list     # 当前目标实际编入的用例，不执行
    ./x86/bin/lsx_tests            # 全部用例
    ./x86/bin/lsx_tests | tail -5  # 只看汇总

### 使用自定义目标

    make run_tests                 # 运行 lsx_test 标签下的测试，不含 LAN 主动发包项

### 交叉编译平台说明

交叉编译可构建目标平台的 `lsx_tests` 和示例。只有构建不能证明能执行；配置 `CMAKE_CROSSCOMPILING_EMULATOR` 或复制到目标机运行，详见 [交叉编译与验证](../example/Platforms/README.md)。

启用 `ENABLE_TESTS` 后将注册核心回归与独立的网络／IPC 验证；看 `ctest -N` 了解当前平台的实际清单。`BUILD_EXAMPLES=ON` 也会编译 `lsx_tests`，供示例专项验证使用。

### WebSocket 专项

```sh
cmake -S . -B build/ws -DENABLE_TESTS=ON
cmake --build build/ws --target lsx_tests -j 2
(cd build/ws && ctest --output-on-failure -R '^lsx_websocket_tests$')
```

`lsx_websocket_tests` 是 CTest 条目，直接执行 `lsx_tests test_websocket.cpp` 也可运行这组用例。专项仅在本机回环接口使用临时端口，不访问外网。全量套件另含 Unix 域套接字等需要系统权限的用例。广播、组播只标为 `lan`，且默认跳过；获准在隔离网络发包后，可在构建目录执行 `LSX_ENABLE_LAN_TESTS=1 ctest --output-on-failure -L '^lan$'`。详见[传输验证清单](../docs/coverage/transport.md)。

## 输出格式

    [ RUN  ] Suite.CaseName
    [ PASS ] Suite.CaseName
    [ FAIL ] Suite.CaseName —— 异常: 断言失败原因
    ...
    ========== 测试汇总: 257 通过, 0 失败, 共 257 ==========

- 每个用例抛异常即判 FAIL（框架捕获 std::exception 与 ... 两种）
- 进程退出码：至少一项通过且无失败返回 0，有失败返回 1，筛选无匹配返回 2，全部跳过返回 77。混合跳过时必须另读汇总
- 汇总行给出通过/失败/总数

## 编写新用例

### 最小示例

新建 examples/test_mymodule.cpp，另在 tests/ 放同名转发文件，修改后运行 `python3 scripts/test-index.py` 更新索引：

    #include "../tests/test_framework.h"
    #include "MyModule/MyHeader.h"

    LSX_TEST(MyModule, BasicBehavior) {
        MyType obj;
        LSX_EXPECT_TRUE(obj.isValid());
        LSX_EXPECT_EQ(obj.value(), 42);
        LSX_EXPECT_NEAR(obj.ratio(), 1.5, 1e-9);
    }

**无需手写 main、无需注册列表、无需改 CMake**——LSX_TEST 宏通过静态 Registrar 自动把用例登记进全局 registry，CMakeLists.txt 用 file(GLOB *.cpp) 自动收集新文件。

### 宏参考

| 宏 | 语义 |
|----|------|
| LSX_TEST(suite, name) | 定义一个用例；suite/name 必须是合法 C++ 标识符（用于拼接内部函数名，不能含空格/点） |
| LSX_EXPECT_TRUE(cond) | cond 为假则输出断言位置并抛异常 |
| LSX_EXPECT_EQ(a, b) | a == b，否则失败（打印表达式文本） |
| LSX_EXPECT_NEAR(a, b, eps) | a 落在 b ± eps 内 |

失败信息包含表达式文本、__FILE__、__LINE__，便于定位。

### 断言之外的检查

框架只提供三个断言宏，其余用标准 C++ 组合即可：

    LSX_EXPECT_TRUE(std::string(reinterpret_cast<char*>(buf), n) == "hello");
    LSX_EXPECT_TRUE(a != b);
    LSX_EXPECT_TRUE(vec.empty());

复杂条件建议先算出布尔量再 LSX_EXPECT_TRUE，可读性更好。

## 用例命名约定

- suite 用模块名或类名：ThreadWrapper、Serialize、ConfigStore、StateMachine
- name 用 CamelCase 描述行为：OnceFiresAfterDelay、GuardRejectedRecordedInHistory
- 回归缺陷的用例名带语义提示：PeriodicFiresRepeatedly、CircularQueuePeekAfterV06Fix
- 一个文件内 suite.name 组合不可重复（宏会生成同名静态函数）

## 测试编写规范（本库实战沉淀）

1. **每个用例必须自洽**：不依赖其它用例的执行顺序或残留状态（registry 顺序按静态初始化，跨编译单元不保证）。
2. **临时文件用唯一路径**：文件名带 getpid()，避免并行/重复运行冲突；用完 std::remove。
3. **并发用例必须无死锁退出**：用 std::atomic&lt;bool&gt; stop 控制观察线程，配合 sleep_for 退避；不要用无限 yield() 空转抢锁（曾因此伪装成库死锁）。
4. **阻塞 IO 一律设超时**：socket/UDS/串口用例先 setReceiveTimeout(ms)，否则 CI 会挂死。
5. **检查所有返回值**：Enqueue/send/create 失败时静默返回，不检查会伪装成"丢数据"。
6. **用已知标准向量**：CRC32 "123456789"、FIPS-197 AES、SHA-256 "abc"、RFC 4231 HMAC 等验证算法正确性，不只用回环。
7. **损坏输入用例**：解析器/解码器必须测截断、非法字符、长度溢出，确认不崩溃且有确定的失败标志。
8. **无硬件可测**：Bus 模块用"可注入 fd" + socketpair 回显；真实 /dev 设备的 ioctl 路径留给目标板集成测试。
9. **头文件自包含回归**：test_interfaces.cpp 同时 include 全部便利头，验证跨模块 include 路径修复不回潮。

## 扩展方式

### 加一个新模块的测试

1. 新建 examples/test_&lt;module&gt;.cpp，include ../tests/test_framework.h + 模块头；tests/ 里只放同名兼容入口并刷新用例索引
2. 写 LSX_TEST(...) 用例（参考上面的最小示例）
3. cmake .. -DENABLE_TESTS=ON && make -j && ctest（可用 ctest -N 确认注册结果）

### 加新的断言宏

编辑 tests/test_framework.h，仿照 LSX_EXPECT_TRUE 加宏定义。断言宏必须**抛异常**（框架靠异常判失败），不能直接 abort()。例如：

    #define LSX_EXPECT_THROW(expr, ExType)         do { bool caught = false;              try { (void)(expr); } catch (const ExType&) { caught = true; }              if (!caught) { std::printf("    断言失败: %s 应抛异常
", #expr);                             throw std::runtime_error(#expr); } } while (0)

### 调整 CTest 超时

tests/CMakeLists.txt 中 set_tests_properties(lsx_deep_tests PROPERTIES TIMEOUT 120)；用例增多时可上调。

## 功能与测试文件

测试文件、示例对应关系、平台条件及仍待实测的项目见 [功能覆盖清单](../docs/coverage/README.md)。`LSX_SKIP(reason)` 用于环境确实不满足前置条件的用例；失败断言不能改写为跳过。硬件和真实网段验收应独立记录。

## 常见问题

**Q：加了 test_xxx.cpp 但没被执行？**
A：先确认启用了对应模块和平台开关。可重新配置并执行 `ctest -N` 核对注册结果；新增网络／IPC 用例会在配置阶段按用例名注册。

**Q：用例挂死（超时 120s）？**
A：多半是缺少超时设置的阻塞 IO 或观察线程没退出。按上面"测试编写规范"第 3/4 条检查；可用 timeout 30 ./x86/bin/lsx_tests 快速定位停在哪个 [ RUN ]。

**Q：如何只跑某个模块的用例？**
A：传入一个或多个源文件名。例如 `./x86/bin/lsx_tests test_config.cpp test_configstore.cpp` 只运行配置相关用例。也可传 `Suite.Case` 运行单个注册用例。要运行配置示例，用 `ctest -R "^example_config$" --output-on-failure`。参数不匹配任何用例会返回非零。

**Q：CI 里怎么用？**
A：cmake -DENABLE_TESTS=ON && make -j && ctest --output-on-failure；退出码非 0 即失败，无需解析输出。CTest 会把明确返回跳过状态的单独条目标为 Skipped；应另外记录跳过数和具体前置条件。
