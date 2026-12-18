# LIBLSX 0.9.0｜源码升级说明

本版基于 `v0.8.5`，提供 [Linux 与 Windows 的 8 套预编译 SDK](https://github.com/jinbilianshao99/liblsx/releases/tag/v0.9.0)。升级前清空旧构建缓存，在新目录安装，同步更换头文件和库，重编所有调用者。保留 `SOVERSION=3`；未新增公开对象成员，未做全量 ABI 兼容认证。CMake 包用精确版本匹配，若指定版本请改用 `find_package(lsx 0.9.0 EXACT CONFIG REQUIRED)`。

## 先处理这四处调用

1. **配置名称**：原来可写入但不能无损重读的键（如 `a=b`）现在由 `set` / 非空指针 `bind` 抛出 `std::invalid_argument`。先调用 `ConfigStore::validName(section,key)`，需要等号时放在值里。已写出的 `a=b=42` 仍按键 `a`、值 `b=42` 解释，无法自动猜测原意。
2. **GPIO**：保留旧接口。改用 `bool high; if (pin.tryReadGPIOState(high)) { /* 成功 */ }`。失败不改输出；`hanError()` 只反映构造时状态。
3. **Buffer**：跨边界读写是短操作；核对返回值。区间重叠按搬移语义，扩容新字节为 0，超出容器上限返回 false 且保留旧值。
4. **FrameParser**：超长未终止帧后的新帧头不再被吞；批量输入对普通 1/2 字节帧尾加快，回调仍同步。私有方法不再使用 Qt 宏名 `emit`；批量入口改为库内实现，使用新头须链接新库。

## 按场景使用

- [入门与全模块说明](example/README.md) · [固定容量 ByteRing 与 Endian](example/Embedded/README.md) · [平台工具链](example/Platforms/README.md)。
- [功能覆盖矩阵](docs/coverage/README.md) · [命名断言](examples/TEST_CASES.md) · [实测报告](docs/VALIDATION-0.9.0.md) · [复现性能测量](benchmarks/README.md)。
- 测试实现位于 `examples/test_*.cpp`，原 `tests/test_*.cpp` 为转发入口。不要将两份同时编译。核心构建不需要 SQLite、Python、QEMU 或 HTTP 服务。可选项见 [SQLite 与配置服务](example/Optional/README.md)。
- 默认仍为静态库和动态库共用一次编译，OpenMP、示例、测试与性能基准默认关闭。Windows 不包含 Linux 板级总线与 POSIX IPC。旧版说明归档在 [0.8.5](docs/RELEASE-0.8.5.md)。
