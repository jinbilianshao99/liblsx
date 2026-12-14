# liblsx 0.8.5｜对照 v0.8.4 审查报告的 58 项处理记录

审查基线：`158a5582f10b2ee1587c23fe57c75f1743ad4532`。编号和优先级沿用原报告。**58 项均有对应改动，不代表 58 个运行缺陷，也不代表所有平台已验收。** 其中唯一 P1 是可选 SQLiteDB 的事务隔离。只使用核心库的程序不受该项影响，但本版仍须重新编译。

| 范围 | P1 | P2 | P3 | 合计 |
|---|---:|---:|---:|---:|
| 核心模块 | 0 | 22 | 26 | 48 |
| 可选 SQLiteDB / ConfigServer | 1 | 4 | 1 | 6 |
| 构建、测试入口及 SDK | 0 | 3 | 1 | 4 |
| **合计** | **1** | **29** | **28** | **58** |

下表按原审查顺序列出改动和**模块级验证证据**。路径均相对源码根目录。带「文档」「示例」「测试」的条目说明交付范围，不把契约澄清算成底层行为改变。测试文件是复核入口；文档摘录、替身接口、链接记录桩和部分重复试验为专项验证，不一定包含在默认测试中。各轮结果不累加，整合构建和最终测试数字以 `docs/VALIDATION-0.8.5.md` 为准。

## 升级前先看

1. **换库时也换头文件。** 共享库 ABI 主版本从 2 升至 3（`liblsx.so.3`）。请安装到空目录，清理应用的旧构建缓存，并用同一版头文件和库重编所有调用方、静态链接程序和插件。不要把 `.so.2` 软链接到 `.so.3`。例如 POSIX `SerialPort` 改为持有独立的打开会话，本次 Linux x86_64 下对象大小由 152 变为 104 字节；其他平台不据此推断。`CircularQueue` 的存储、状态机的活动超时容器及可选 SQL 组件布局也有变化。`ConfigStore` 浮点模板需要新版实现。
2. **调整容易编译失败的调用。** `Result::map` 不再隐式把原生数组引用变为指针。优先返回独立的 `std::array`；显式借用必须由调用者确保源对象存活，尤其注意回调的 `auto` 已提前退化为指针的情况。临时写入器先写 `auto bytes = makeWriter().data();`，再写 `BinaryReader r(bytes);`。读取结束前不移动、改写或释放 `bytes`。具名写入器仍返回只读引用，`std::move(w).data()` 会移出非常量缓冲区；取成员函数指针须指定重载。
3. **使用可选组件时检查并发和监听方式。** SQLite 同一连接的事务会阻塞其他线程；先结束事务再等待使用该连接的线程。事务不可复制、移动、嵌套，须由创建线程提交。锁冲突不再读作空结果。ConfigServer 的 `run()` 现为阻塞式、返回 `bool`，旧 `void` 成员函数指针须改签名。默认只监听 `127.0.0.1`；确需非回环地址时先落实访问控制，再显式用 `runOn(host)`。默认路由无鉴权。详见 `tests/optional/README.md`。
4. **更新接入和资源处理。** CMake 使用 `lsx::static` 或 `lsx::shared`。WebSocket 仍编入 DataTransfer 与同一个 liblsx，不新增 Boost、独立开关或单独的库。Timer 句柄不再按每个轮从 1 起号；仅由所属实例检查是否活动，不跨进程或独立库副本持久化。共享内存创建者检查 `Destroy()`，非所有者如需知道清理是否成功，可用新增的 `TryDetach()`。

## 核心模块

### Thread · 3 项

入口：`src/Thread/`、`tests/test_thread.cpp`。

| 编号 | 等级 | 改动 | 验证与限制 |
|---|---|---|---|
| THR-01 | P2 | `ThreadWrapper` 在锁内取走停止目标，等待旧线程退出后不再清除新绑定。 | `RestartKeepsRebindWhileJoining`、`StopKeepsRebindWhileJoining` 在旧版失败，新版均保留并执行新任务。 |
| THR-02 | P2 | `Scheduler` 的私有线程即便先收到停止请求也完成注销、释放捕获对象，不执行待停用户回调。 | `SelfStopReclaimsPendingTasksAcrossReuse` 连续 16 轮，弱引用释放、延迟回调执行 0 次。回调内自停仍不等待全组退出。 |
| THR-03 | P3 | 示例：`Include/Thread/ICommunicator.h` 引用 `examples/example_thread_queue.h`，关闭唤醒、排空并等待接收线程。 | 提取头文件示例编译，按序输出 Hello、Goodbye 后退出。示例方法不是库新增接口。 |

### DataTransfer（含 WebSocket）· 6 项

入口：`src/DataTransfer/`、`tests/test_datatransfer.cpp`、`tests/CMakeLists.txt`；在 `example/DataTransfer/` 原手册内增量更新。

| 编号 | 等级 | 改动 | 验证与限制 |
|---|---|---|---|
| DT-01 | P2 | POSIX 串口分离会话锁与读写锁，非阻塞分段等待，关闭取消在途操作，保留短写进度。 | Linux PTY 背压下能反向读、关闭、重开，暂停后排空 128 KiB 数据逐字节一致。20 ms 是轮询步长，不是关闭上限；写入失败可能已发出部分数据。 |
| DT-02 | P2 | UDP 等待读锁与收报文共用同一个截止时间；非正超时仍无限等待。 | `ReaderQueueUsesNewCallDeadline` 和客户端排队验证中，后来的短超时不会等到前一次长超时结束。 |
| DT-03 | P2 | Windows 串口设置超时失败时尝试恢复配置，关闭并作废句柄，保留错误并返回失败。 | **模拟**：Linux 上用 Win32 API 替身验证实际分支的错误保留、只关一次、重新打开及超时不重放。未在 Windows SDK 或物理串口上验证。 |
| DT-04 | P3 | UDP 客户端、广播、组播拒绝目的端口 0；服务端仍允许绑定 0 分配临时端口。 | `DestinationValidationKeepsEphemeralBind` 校验三类错误配置和合法边界 65535，未发送真实广播。 |
| DT-05 | P3 | `EndpointText.h` 统一在调用系统接口前拒绝含内嵌 NUL 的地址和设备名；不检查二进制载荷。 | 错误 TCP、UDP、组播地址及带后缀的有效 PTY 路径均被拒绝；COM 路径仅模拟。 |
| DT-06 | P3 | 测试与指南：首跑只跑本地项；广播、组播仅标 `lan`，测试体还需显式设置 `LSX_ENABLE_LAN_TESTS=1`。 | 核对 23 项本地与 2 项 LAN 标签互斥，23 项本地通过。未执行真实 LAN 验证。 |

### MemoryManagement · 4 项

入口：`Include/MemoryManagement/`、`src/MemoryManagement/SharedMemory.cpp`、`tests/test_memory.cpp`、`tests/test_memory_cleanup.cpp`。

| 编号 | 等级 | 改动 | 验证与限制 |
|---|---|---|---|
| MEM-01 | P2 | `CircularQueue` 成功构造返回值后才提交出队，旧资源锁外释放。非平凡析构元素改用独立节点，有额外分配成本。 | 仅可复制对象、构造异常回滚、队满不复制、清空期间入队和索引回绕通过。元素构造期间不得重入同一队列。 |
| MEM-02 | P2 | Windows 映射和句柄、System V 映射和待删除状态分别跟踪，部分清理失败后保留重试，不重复清理成功项。 | **模拟**：两类状态测试及 Win32、System V 函数桩验证重试、回滚和复用。不是平台真实资源清理失败的实测。 |
| MEM-03 | P3 | 示例：`lsx_memory.h` 改为每块 3 字节、容量 5 块，并处理写失败。 | 摘取编译后输出 `FixedSizeQueue size: 1`；`UmbrellaHeaderExample` 还验证不足 3 字节会被拒绝。 |
| MEM-04 | P3 | 文档：`Buffer.h` 和指南明确 `Capacity()` 是当前可读写字节数，不是底层分配空间。 | `CapacityIsWritableBytes` 验证从 64 缩至 8、清空后为 0。库行为不变。 |

### LockManager · 2 项

入口：`Include/LockManager/LockGuard.h`、`example/LockManager/`、`tests/test_lock.cpp`。

| 编号 | 等级 | 改动 | 验证与限制 |
|---|---|---|---|
| LCK-01 | P3 | 文档：仅在时长参数能调用定时接口时走定时分支，否则立即尝试一次。 | 仅接收整毫秒的自定义锁分别传 10 ms、100 µs，验证定时或立即尝试各一次，不是计时精度测量。 |
| LCK-02 | P3 | 示例：手册 第 6.4 节 与 `examples/example_lock.cpp` 在取消息后释放队列锁，再输出或模拟处理。 | 提取手册代码运行 5 轮，消息 0–4 各消费一次，两名消费者均退出。锁策略不变。 |

### Logger · 3 项

入口：`src/Logger/`、`tests/test_logger.cpp`。

| 编号 | 等级 | 改动 | 验证与限制 |
|---|---|---|---|
| LOG-01 | P2 | `LogWriter.cpp` 为轮转快照独占创建同目录短临时名，不再拼接原长文件名。 | `RotationAtDirectoryNameLimit` 验证 244、245、255 字节和含中文的 255 字节名称，轮转后保留末两行。仅限测试文件系统。 |
| LOG-02 | P3 | `Logger.cpp` 保存首次成功建立文件输出时解析的绝对路径。 | `FileModePinsFirstResolvedRelativePath` 切换工作目录和输出模式后仍写原文件。 |
| LOG-03 | P3 | `LogFormatter.cpp` 的源码标签同时识别两种斜线，不改变实际输出路径规则。 | `SourceLabelsStripBothKindsOfSeparators` 检查混合路径、纯文件名及空指针。 |

### Timer · 2 项

入口：`src/Timer/Timer.cpp`、`tests/test_timer.cpp`、`example/Timer/`。

| 编号 | 等级 | 改动 | 验证与限制 |
|---|---|---|---|
| TMR-01 | P2 | 各轮在同一已加载库内共用原子 64 位序列，0 无效；错轮查询和取消返回失败。 | 双轮并发各注册 64 次，验证共享索引、错误归属和已销毁轮的旧句柄。未实测计数耗尽。 |
| TMR-02 | P3 | 文档：分别给出已安装 SDK 的 `find_package` 和源码 `add_subdirectory` 用法。 | 提取手册新建消费项目，安装与源码两种方式各验证静态、动态，4/4 编译链接运行成功。 |

### EventBus · 2 项

入口：`Include/EventBus/EventBus.h`、`tests/test_eventbus.cpp`、`tests/check_eventbus_docs.sh`。

| 编号 | 等级 | 改动 | 验证与限制 |
|---|---|---|---|
| EVT-01 | P2 | 发布用 `std::addressof` 取得事件真实地址。 | 分别用已删除取址和重定向取址的事件编译运行，确认收到本次对象。 |
| EVT-02 | P3 | 文档：补齐入门示例，先移动有效句柄，再复制、发布和共享退订。 | 独立脚本提取两段说明代码，验证输出、状态和订阅数，未计入 CTest。 |

### Serialize · 2 项

入口：`Include/Serialize/Serialize.h`、`tests/test_serialize.cpp`、`examples/example_serialize.cpp`。

| 编号 | 等级 | 改动 | 验证与限制 |
|---|---|---|---|
| SER-01 | P2 | `BinaryWriter::data()` 按值类别返回引用或独立向量；拒绝 `BinaryReader` 直接借用临时向量。 | 常量和非常量两种右值借用均按预期编译失败；具名缓冲区往返通过。裸指针寿命仍由使用者负责。 |
| SER-02 | P3 | 文档与示例：区别未知标签、不支持的类型码 `BadWireType` 与业务类型或范围不合规，缩窄前验证。 | 提取 `parseRecord` 核验三类输入；`WireFormatDoesNotEnforceDeviceIdSchema` 验证后续字段仍对齐。线格式不变。 |

### IPC · 3 项

入口：`src/IPC/IpcSocket.cpp`、`src/IPC/ListenerWait.h`、`tests/test_ipc.cpp`。**当前环境不允许使用 AF_UNIX，系统返回 EPERM。** 本模块独立验证 19 项中 3 通过、16 跳过。以下结果不能作为真实套接字验收。

| 编号 | 等级 | 改动 | 验证与限制 |
|---|---|---|---|
| IPC-R1 | P2 | 关闭监听器时主动写唤醒管道，不再依赖所有写端都关闭。 | 管道与 fork 独立验证 20 轮，子进程持有写端时仍能唤醒。完整 `CloseInterruptsAcceptWhileChildHasListener` 跳过。 |
| IPC-R2 | P3 | `acceptClient()` 从入口起计时，排队与轮询共用截止时间；不改变普通接收排队语义。 | `AcceptDeadlineIncludesQueue` 验证受阻后的剩余预算。真实并发接入 `QueuedAcceptRespectsOwnTimeout` 跳过。 |
| IPC-R3 | P3 | 测试：路径负例先检查环境能力，关闭用例只接受 `PeerWriteClosed`。 | 原先误报通过的两项路径负例和关闭测试单跑均返回 77，表示跳过；正常路径和 EOF 行为仍需复测。 |

### Result · 2 项

入口：`Include/Result/Result.h`、`tests/test_result.cpp`、`tests/check_result_arrays.sh`。

| 编号 | 等级 | 改动 | 验证与限制 |
|---|---|---|---|
| RES-01 | P2 | 在数组类型退化前拒绝原生数组引用，手册补充拥有数据或显式借用两种迁移方式。 | 具名或临时结果搭配成员指针或数组引用回调，4 种均按预期编译拒绝；独立快照和有效期内借用通过。 |
| RES-02 | P3 | 左值 `map` 从只读错误源直接构造目标分支，支持可复制但显式禁用移动的错误类型。 | `CopyOnlyErrorMap`、`ErrorMapRespectsMoveExceptions` 覆盖跳过错误回调、复制次数、跨 void 传递和移动异常。 |

### Bus · 4 项

入口：`Include/Bus/Bus.h`、`src/Bus/Bus.cpp`、`tests/test_bus.cpp`。仅验证注入描述符和模拟系统调用，不是 I²C / SPI 板级测量。

| 编号 | 等级 | 改动 | 验证与限制 |
|---|---|---|---|
| BUS-01 | P2 | 注入写对 socket 和管道分别处理 SIGPIPE，保留原信号状态，不改全局处理器、不重发短写。 | `ClosedSocketAndPipeReportErrors` 验证对端关闭返回带 EPIPE 的错误，另核对信号掩码及原待处理信号。 |
| BUS-02 | P2 | 新增 `readRegister16LE`、`writeRegister16LE` 复用寄存器事务；文档指出两次 raw 操作不等价于组合读。 | `LittleEndianRegisterAddress` 检查字节序；ioctl 记录桩验证一次组合读包含两条消息。未验证总线波形。 |
| BUS-03 | P3 | 契约与示例：`close` 等当前操作结束，不负责取消；补充超时、对端收尾和借用句柄生命周期说明。 | `CloseWaitsForOutstandingReply` 验证补齐响应后读和关闭均完成。未给底层驱动增加总超时。 |
| BUS-04 | P3 | 旧 `speedHz()` 失败返回 -1、过大饱和到 INT_MAX；新增 `speedHzExact()` 返回完整无符号配置值。 | `ExactSpeedAndLegacySaturation` 覆盖 1、INT_MAX 前后、UINT32_MAX 和关闭后行为。不是物理时钟测量。 |

### Protocol · 2 项

入口：`src/Protocol/FrameParser.cpp`、`tests/test_protocol.cpp`、`example/Protocol/`。

| 编号 | 等级 | 改动 | 验证与限制 |
|---|---|---|---|
| PRO-01 | P2 | `extractFrames` 临时容量至少容纳整个帧头，保留首批短分片的匹配尾部。 | `BatchRetainsLongHeaderAtEverySplit` 对 18、64 字节帧头共 88 个切分点，与常驻解析器对照通过。 |
| PRO-02 | P3 | 文档与示例：组合示例对二进制采样和校验区成对转义、还原并核验长度。 | 提取示例遍历 65,536 个采样值、526,592 次分片往返。只改变示例双方约定，不改变默认线格式，不能只升级一端。 |

### Crypto · 2 项

入口：`src/third_party/tiny-AES/`、`CMakeLists.txt`、`scripts/check-crypto.sh`。

| 编号 | 等级 | 改动 | 验证与限制 |
|---|---|---|---|
| CRY-01 | P2 | 三种 AES 变体及嵌入源文件均显式引用带目录的内部头文件。 | **编译模拟**：将冲突头置于搜索路径首位，旧版编译失败，新版通过。不是在大小写不敏感文件系统上的实测。 |
| CRY-02 | P3 | SDK 安装清单排除私有第三方头，保留说明和许可文件。该安装变更仅在本项计数。 | 从空目录全新安装后直接包含 `Crypto/lsx_crypto.h`，三种公开模式均能编译；带内部头的对照目录被拒绝。 |

### Compress · 2 项

入口：`Include/Compress/Compress.h`、`src/Compress/Compress.cpp`、`tests/test_compress.cpp`。

| 编号 | 等级 | 改动 | 验证与限制 |
|---|---|---|---|
| CMP-01 | P3 | 固定缓冲 `rleEncodeTo` 超过 64 MiB 单帧原文上限返回 `LimitExceeded`、写入 0。旧向量 `rleEncode` 行为不变。 | `RleCallerBufferPlainLimit` 验证上限可编解码，超出 1 字节时输出区不变。大输入如需用同库解码，须分帧并保留各帧长度。 |
| CMP-02 | P3 | `Status` 末尾增加 `UnsupportedDictionary`。能识别含预置字典标识的 zlib 头，不表示已验证剩余数据或支持字典解压。 | `ZlibPresetDictionaryStatus` 比较有无字典的同一记录。旧 `zlibDecompress` 仍返回空向量；穷举状态的代码需补分支。 |

### Config · 5 项

入口：`src/Config/ConfigStore.cpp`、`Include/Config/`、`tests/test_config.cpp`、`tests/test_configstore.cpp`。

| 编号 | 等级 | 改动 | 验证与限制 |
|---|---|---|---|
| CFG-01 | P2 | `ConfigStore::load` 完整读取、关闭成功才提交；读错误通过 Result 返回。 | `ReadFailurePreservesState` 验证原值、绑定和通知不变。配置提交后业务回调抛出的异常仍传播。 |
| CFG-02 | P2 | 浮点写入固定经典区域，读取用独立 C 数值区域，不修改全局设置。 | `FloatingPointLocaleRoundTrip`、`FloatingRangeAndSyntax` 检查逗号区域、往返、后缀、非有限值和越界。 |
| CFG-03 | P3 | `toString` 按登记顺序保存所有节，包括空节。 | `EmptySectionsPersistInOrder` 检查删除最后一键后往返、全空节、大小写和顺序。 |
| CFG-04 | P3 | 文档：旧 `INIReader` 仍允许自动基数和数字前缀；与严格转换区分。 | `LegacyNumericPrefixes` 对比 `09`、`8000ms`、`1.25s`。未改变旧解析器行为。 |
| CFG-05 | P2 | `GPIOReader.h` 的 `WriteGPIOState` 检查写入、刷新及关闭结果。 | `ReportsBufferedWriteFailure` 用普通文件和子进程写入限制验证失败返回 false。未触碰 GPIO 引脚。 |

### StateMachine · 4 项

入口：`Include/StateMachine/StateMachine.h`、`tests/test_statemachine.cpp`。

| 编号 | 等级 | 改动 | 验证与限制 |
|---|---|---|---|
| FSM-01 | P2 | 在通知观察者前固定本次未匹配事件的严格模式结果，回调中的模式切换从下一事件生效。 | `StrictnessChangesApplyToNextEvent` 分别从严格和非严格模式起步，观察与返回值一致。 |
| FSM-02 | P2 | 按实际节点数遍历父链，不在 32 层截断。`setParent` 遇直接或间接环，在修改前抛出 `std::invalid_argument`。 | `DeepParentsBeatWildcard` 覆盖 1、31、32、33、40、256 层；另验证拒绝成环时保留旧关系。 |
| FSM-03 | P3 | 手动 `tick` 抛异常时，仅把同一计时周期尚未尝试的事件放回队列；已尝试项不自动重放。 | 验证动作抛错后恢复未尝试项；已提交自转换的进入动作抛错时不恢复旧周期事件。 |
| FSM-04 | P3 | 取消状态与事件键的隐式默认构造要求，状态和事件须能复制、判等，状态还须能赋值并提供哈希。特殊键可用 `toDotWith` 提供命名函数。 | `NonDefaultConstructibleKeysAndCustomDot` 编译运行，覆盖父链、超时、转换、历史记录和图标签转义。 |

**另外两个核心模块**：Checksum、Channel 在原审查中均无待修编号，不新增问题数，也不据此宣称没有其他缺陷。

## 可选 SQLiteDB / ConfigServer · 6 项

入口：`Include/SQL/SQLite3/SQLiteDB.h`、`Include/Config/ConfigServer/ConfigServer.h`；独立验证 `tests/optional/sqlite_regression.cpp` 与 `tests/optional/config_server_regression.cpp`，不计入核心库测试数。模块测试用仓库 3.48.0 声明头和系统 SQLite 3.46.1 动态库的兼容 API；没有运行仓库预编译的 SQLite。未使用这两个组件时，核心库不要求链接 SQLite。

| 编号 | 等级 | 改动 | 验证与限制 |
|---|---|---|---|
| SQL-01 | P1 | 连接记录事务所有者，同一连接的其他线程等待事务结束；连接随共享状态存活，异常回滚后避免误写。 | 临时库双线程：A 回滚后只剩 B，A 提交则两行都在。另验嵌套拒绝、提交失败回滚、异线程提交拒绝与析构。未模拟存储硬件故障。 |
| SQL-02 | P2 | 预编译、绑定、执行错误不再返回缺表、空表或部分结果。`SQLiteDB::Error::code()` 保留错误码，仍能按 `std::runtime_error` 捕获。 | 两连接争用同一临时库时查表与查询均报告锁冲突；释放后可正常读取。使用默认回滚日志，不外推至 WAL。 |
| SQL-03 | P2 | 在保存点内清表；存在序列表时才清对应记录，失败回滚。 | 普通表、自增复位、外层回滚和延迟外键检查失败均验证数据与序号。 |
| SQL-04 | P3 | 只有 offset 时生成 `LIMIT -1`，避免无上限分页语法错误。 | 验证仅偏移、显式上限、零行上限和越界偏移。分页应使用稳定排序。 |
| CFGS-01 | P2 | 绑定成功后才报告端口。`run()` 返回运行结果，提供 `runOn(host)`、`listeningPort()`、`stop()`。 | IPv4 回环验证临时端口、重复启动、端口冲突、空地址和停止。未验外部接口或浏览器。 |
| CFGS-02 | P2 | `updateAffected`、`removeAffected` 在锁内返回影响行数；PUT 和 DELETE 无匹配记录时返回 404，不发新通知。 | 并发删除同一 ID 得到一次 200、一次 404；重复更新或删除缺失 ID 无新通知。通知是可合并的布尔标志。 |

## 构建、测试入口及 SDK · 4 项

入口：`CMakeLists.txt`、`build_all.sh`、`scripts/package-linux.sh`、`scripts/sdk-files.txt`、`scripts/check-build.sh`。以下是构建模块的独立对照，未计入后来新增的其他模块用例。

| 编号 | 等级 | 改动 | 验证与限制 |
|---|---|---|---|
| BLD-01 | P2 | 顶层每次更新 CTest 入口，按开关注册子目录，关闭后不再执行磁盘上的旧程序。 | 同目录开、关、再开，独立对照 CTest 数量 57→0→57；父项目有自测时关闭子项目仅剩父项。此处不是最终测试总数。 |
| BLD-02 | P2 | 不再独立编译默认 AES C 单元；私有 miniz C 函数加前缀，在 GNU 共享库隐藏私有 C 符号。 | 静态、动态库均不再定义原 44 个 miniz 和 8 个 AES C 名称；独立 miniz 对象放在库前或库后都能链接运行。不得依赖原内部入口。 |
| BLD-03 | P2 | 构建和 SDK 打包按清单隔离，核对实际归档成员，保留许可证。 | 加入 5 个额外标记文件后均未进入归档；清单、摘要、解压后入门程序及静态/动态消费端检查通过。路径清单不审查文件内容。 |
| BLD-04 | P3 | 编译前检查整组平台参数，未知或空项报错。`--strict` 下已知目标缺工具链也失败。 | 拼错平台、空值和严格模式缺 ARM64 工具链均在 CMake 前失败。非严格模式仍可跳过缺失目标，不代表已完成 ARM 编译。 |

## 尚需目标环境验收

- **IPC**：在允许 AF_UNIX 和 fork 的 Linux 运行 `test_ipc.cpp` 与 IPC 示例。逐项检查连接、关闭、排队和子进程持有监听器场景；进程退出成功不等于无跳过。
- **设备与网络**：原生 Windows 串口和共享内存、POSIX 物理串口、GPIO、I²C / SPI、真实浏览器及隔离 LAN 广播/组播仍需实测。PTY、函数桩、回环、普通文件和模拟头搜索均不能替代实机。
- **部署平台**：本表证据来自 Linux x86_64、C++17。请在实际 ARM 工具链、目标运行库和设备上重建并验证。有限并发复测不等于全时序、硬实时、断电恢复或长期压力认证。
