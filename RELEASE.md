# LIBLSX 0.10.1 发布说明

本次补丁修复日志、网络通信、线程池及 Windows 编译问题。Linux 继续使用 `liblsx.so.4`。建议在新目录安装，并重新编译引用模板和内联函数的应用。按版本查找时使用 `find_package(lsx 0.10.1 EXACT CONFIG REQUIRED)`。

## 七项修复

1. `RotatingFileWriter` 检查刷新、关闭和改名结果。备份失败时保留当前日志，增加错误计数，下次写入重试。触发失败的消息不会自动补写。
2. TCP 和 UDP 在无法创建取消通知时返回失败，避免阻塞等待无法被关闭操作唤醒。资源恢复后可以重试创建。
3. 修复 Windows SDK 的 `min` 和 `max` 宏与库、公共头文件及测试的冲突，MSVC 无需额外编译参数。
4. `Logger::SetFilePath` 支持调整独占文件的行数上限。若同路径仍有其他写入器且上限冲突，保留原输出器并增加错误计数。
5. TCP 发送期间修改超时若返回失败，后续调用继续沿用原超时值。
6. 线程池在工作线程退出前注销其 ID，外部线程复用该 ID 后仍可正常调用 `waitIdle()` 和 `shutdown()`。
7. MSVC 下 `ThreadPool::enqueue` 和 `submit` 支持仅可移动的参数与回调，包括 `unique_ptr` 和捕获 `future` 的闭包。

## 下载与兼容性

[下载 v0.10.1 SDK 和 SHA256SUMS](https://github.com/jinbilianshao99/liblsx/releases/tag/v0.10.1)。Linux 提供 x86_64、i686、armv7hf 和 aarch64，Windows 提供 x86_64、i686、armv7 和 aarch64。每个 SDK 含静态库、动态库、头文件、CMake 配置、文档与示例。

**Windows x86 用户请注意工具链变化。** 本版 Windows 预编译包统一使用 LLVM-MinGW UCRT 和 libc++。上一版 Windows x86 系列使用 MinGW-w64 GCC。使用 GCC 或 MSVC 的应用应使用对应工具链从源码重新构建。使用 LLVM-MinGW 包时请将所需运行库与程序一同部署，详见包内 `BUILD-INFO.txt`。

[验证记录](docs/VALIDATION-0.10.1.md) · [上一版升级说明](docs/RELEASE-0.10.0.md) · [测试索引](examples/TEST_CASES.md)
