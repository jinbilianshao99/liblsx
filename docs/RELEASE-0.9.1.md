# LIBLSX 0.9.1｜源码升级说明

本版基于 `v0.9.0`（`f71eda7`），聚焦阶段一审查缺陷修复与下游无缝升级 API。升级前清空旧构建缓存，在新目录安装，同步更换头文件和库，重编所有调用者。保留 `SOVERSION=3`；不改动已有导出函数签名，未做全量 ABI 兼容认证。CMake 包用精确版本匹配，若指定版本请改用 `find_package(lsx 0.9.1 EXACT CONFIG REQUIRED)`。

## 行为变化清单

1. **状态机（`StateMachine`）**：同 `(状态, 事件)` 多条规则改为按优先级（精确 → 父状态 → 通配，同层后注册优先）逐条评估守卫，不再被后注册的失败守卫截断；守卫内先收集候选下标，避免重入 `addTransition` 导致迭代器/指针失效；`onExit`/`onEntry` 执行前拷贝闭包，防止自身被替换引发 UAF；若守卫/`onExit`/`action` 内重入调用 `forceState()` 改变 `generation_`，本次转移中止并返回 `NoTransition`，不再覆盖新状态。
2. **工作线程身份判定（`ThreadWrapper`/`TimerWheel`/`Scheduler`）**：改为基于 `shared_ptr<Control>` 的裸指针 `control_.get()` 并于线程退出时清零，消除自销毁对象地址复用引发的 ABA 问题；`TimerWheel::workerLoop` 按 24 小时切片 `wait_until`，避免 32 位 `time_t` 溢出导致空转；`ThreadPool` 去掉头文件 `thread_local`，改用 `worker_ids_` + 互斥锁判定（解决 Windows DLL/EXE 边界失效）。无公开 API 变化。
3. **WebSocket 边界超时与关闭握手**：消息边界上空闲超时不再关闭会话（会话保持打开，可继续收发）；帧读到一半超时仍会关闭会话。`close()` 等待对端 `Close` 期间收到 `Ping` 不再回复 `Pong`（符合 RFC 6455 §5.5.1）。已完成读取并校验的消息在超时判断前返回。客户端 `Host:` 头剥离 IPv6 `%zone` 并省略默认 `:80` 端口。配套断言由 `WebSocket.ReceiveDeadlineClosesSession` 改名为 `WebSocket.ReceiveIdleTimeoutKeepsSession`。
4. **Windows `SharedMemory::Create`**：遇到 `ERROR_ALREADY_EXISTS` 时关闭句柄并返回 `false`，与 POSIX `IPC_EXCL` 语义一致；`Write`/`Read` 改用 `std::memmove`；头文件文档修正为与真实行为一致（POSIX 键须为已存在文件路径，越界时截断）。
5. **硬件寄存器访问（`RegisterAccess` / `BRAMMapper`）**：`RegisterAccess` 改用 `BRAMMapper` 直接 `mmap /dev/mem`，不再调用 `popen`/`system("devmem")`（需要 `/dev/mem` 权限，保留 `detail::checkRegisterStatus`/`checkedRegisterValue` 供已有测试使用）。`BRAMMapper` 改为 `uint64_t` 物理地址、glibc 32 位下自动使用 `mmap64`、`O_CLOEXEC` 且映射成功后立即关闭 `fd`，`read<T>`/`write<T>` 增加 `is_trivially_copyable && !is_pointer` 编译期约束。
6. **Windows `ConfigStore` 路径与解析**：Windows 下 `load`/`save` 路径按 UTF-8 解释（非法 UTF-8 回退 ANSI）；`loadFromString` 自动跳过开头 UTF-8 BOM；接受 `[section] ; comment` / `# comment` 节头注释；`parseFloating` 接受非零有限的 `ERANGE` 次正规数（如 `1e-310`）；POSIX `save` 改用短同目录临时名并尽力 `fsync` 父目录。
7. **`Crypto/Hash` 空指针与溢出检查**：`sha256`、`sha256Hex`、`hmacSha256`、`base64Encode`、`hexEncode`、`Sha256::update` 遇到 `(nullptr, len > 0)` 抛 `std::invalid_argument`；`base64Encode`/`hexEncode` 增加 `size_t` 上界溢出检查；`constantTimeEquals` 遇等长非空含空指针返回 `false`；`pkcs7Unpad` 改为无早退常数时间掩码实现；`Aes`、`aes_variants`、`Sha256` 与 `hmacSha256` 增加安全擦除。
8. **`ConfigServer` / `SQLiteDB` / `INIReader`**：`ConfigServer` 移除全局 `using namespace httplib;`（`using json = nlohmann::json;` 移入 `LSX_LIB::Config`）；缺失 `key`/`value` 返回 HTTP 400（捕获 `json::out_of_range`）；`:id` 严格解析纯正整数；`runOn` 前调用 `stop()` 会使下一次 `runOn` 立即返回 `true`；POSIX 下设置 `SO_REUSEADDR`。`SQLiteDB` 改为显式字节长度绑定与 `sqlite3_column_bytes` 读取（支持内嵌 NUL）、构造与 `executeSQL` 抛 `SQLiteDB::Error(rc, ...)`、`insert` 提前校验所有行长度、`removeAffected` 仅允许单条 SQL 语句并去掉打开数据库时的 `std::cout`。`INIReader` 默认初始化 `_error = 0` 并移除 `(ini_reader)fgets` 函数指针强转 UB。
9. **Windows `TcpServer`/`UdpServer` 与 POSIX/IPC**：Windows `TcpServer`/`UdpServer` 不再设置 `SO_REUSEADDR`，改为尽力设置 `SO_EXCLUSIVEADDRUSE`；Windows `UdpClient`/`UdpServer`/`UdpMulticast` 创建时关闭 `SIO_UDP_CONNRESET`；Windows `SerialPort` 设置 `ReadIntervalTimeout = MAXDWORD` / `ReadTotalTimeoutMultiplier = MAXDWORD` 并按波特率计算写超时，`size == 0` 提前返回 0；macOS/BSD `TcpClient`/`TcpServer` 补充 `SO_NOSIGPIPE`；`TcpServer`/`WebSocket::Listener`/`IpcServer` accept 循环重试瞬时中止错误；`TcpSend::receiveTcp` 在本地取消且 `recv==0` 时返回 `-1`；`IpcSocket` 仅设 `SO_RCVTIMEO` 并增加 `cancelled` 标志使本地 `close()` 返回 `ECANCELED`（而非 `PeerWriteClosed`）；`IpcServer::create` 在校验通过后才改写 `socket_path_`。
10. **Logger（`FileWriter`）**：Windows 替换 MSVCRT/UCRT 不支持的 `"wbx"` 为 `_sopen_s(_O_CREAT | _O_EXCL | _O_BINARY)` + `_fdopen`；POSIX `publish()` 使用 `fchmod` 保留已有日志文件权限（默认 `0644`）。

## 新增 API

- `Compress::decodeTo(Format, data, len, out, capacity)`：无堆分配、严格单流解码（`RawDeflate`/`Zlib`/单成员 `Gzip`/`Rle`），拒绝尾随字节与多 gzip 成员。
- `Crypto::Sha256`：流式 SHA-256 类（`update` / `finish` / `reset`），析构自动擦除状态。
- `Crypto::randomFill(out, n)` / `Crypto::randomBytes(n)`：操作系统 CSPRNG（Windows `BCryptGenRandom`，Linux `getrandom`，其他 POSIX `/dev/urandom`），已纳入 `Crypto/lsx_crypto.h`，`WebSocket` 内部已复用。
- `ConfigStore::tryGet<T>(section, key)`：返回 `std::optional<T>`（缺失或非法均返回 `std::nullopt`）。
- `ConfigStore::load(path, maxBytes)`：带文件大小上限的加载重载。
- `DataTransfer::errorMutex()`：返回全局错误互斥锁引用，MSVC 链接 DLL 时替代直接导入 `g_error_mutex`。
- CMake：`public_headers` 增加 `CONFIGURE_DEPENDS`；MinGW（含 LLVM-MinGW）DLL 均剔除 `lsx_private_*` 私有 miniz 符号。

## 给 `lsx-transfer` 的迁移提示

1. 解压定长单流改用 `Compress::decodeTo(format, data, len, out, cap)`，移除对 `third_party/miniz` 的私有 `tinfl_decompress` 依赖。
2. 流式文件哈希与安全随机数改用 `Crypto::Sha256` 与 `Crypto::randomBytes()`，可移除 Linux 下仅为此引入的 OpenSSL 依赖。
3. `ConfigStore::loadFromString` 已原生跳过开头 UTF-8 BOM，可删除手工剥离逻辑。
4. 布尔与数值严格解析改用 `ConfigStore::tryGet<T>()`，可删除双次 `getBool` 判断 hack。

## 明确延后到阶段二

- `FileWriter` 满行后每写一次整文件重写的写放大（需重写为多文件滚动 + 持久句柄）。
- Windows `TcpClient`/`TcpServer` `close()` 无法打断对端挂死时的阻塞 `recv()`（需统一唤醒事件/Overlapped I/O）。
- Windows `UdpRead.h` 在 `select()` 之后调用阻塞 `recvfrom()`（需非阻塞/Overlapped 统一模型）。
- Windows `SerialPort` 全双工与重叠 I/O。
- MSVC 下 DLL 导出列表清理（剔除 `lsx_private_*` 私有 miniz 符号）。
- `INIReader` 全局命名空间与宏污染治理。

## 相关文档

- [本版验证报告](docs/VALIDATION-0.9.1.md) · [功能覆盖矩阵](docs/coverage/README.md) · [命名断言](examples/TEST_CASES.md)
- 历史版本归档：[0.9.0](docs/RELEASE-0.9.0.md) · [0.8.5](docs/RELEASE-0.8.5.md)
