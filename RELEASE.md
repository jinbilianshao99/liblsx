# LIBLSX v0.8.5 · 58 项审查整改

基于 v0.8.4（`158a5582f10b2ee1587c23fe57c75f1743ad4532`）。本次保留 18 个功能模块及原说明目录，按编号处理 58 项报告发现，其中 Checksum、Channel 无待修编号。详见[逐项整改对照](docs/REMEDIATION-0.8.5.md)与[验证记录](docs/VALIDATION-0.8.5.md)。[下载四个平台的 SDK 和 SHA-256 校验文件](https://github.com/jinbilianshao99/liblsx/releases/tag/v0.8.5)。

## 升级先读

1. **成套升级，不在旧安装上覆盖。** v0.8.5 的 Linux SONAME 为 `liblsx.so.3`，不是 `liblsx.so.2` 的二进制替代。POSIX `SerialPort` 私有布局、部分内联 C++ 类型和库内符号已变；用新的安装前缀与构建目录，重编应用、插件和中间库，不要混用两套头库或伪造兼容软链接。
2. **WebSocket 仍内置。** 在 DataTransfer 下包含 `DataTransfer/WebSocket.h`，只链接 `lsx::static` 或 `lsx::shared`。旧 `WebSocket/WebSocket.h` 源码入口保留；无独立 WebSocket 库、`ENABLE_WEBSOCKET` 或 Boost。仍不提供原生 `wss://`。
3. **检查几项源代码行为。**
   - 可选 `ConfigServer::run()` 默认仅监听回环，阻塞直到停止并报告结果。确需其他地址再显式使用 `runOn(host)`。服务本身没有身份验证，勿直接暴露到公网；可选 SQLite 组件自行链接兼容的 SQLite，不是核心库新增依赖。
   - `Result::map` 不再隐式将原生数组引用衰减成裸指针；转换为拥有数据的 `std::array`，或明确返回受控生存期的借用对象。
   - `SerialPort` 的关闭会唤醒在途 POSIX I/O；UDP 发送不接受目的端口 0。I²C/SPI 的 `close()` 仍不是阻塞操作的取消接口。具体契约见各原有模块指南。
   - `rleEncodeTo` 与 `rleDecodeTo` 将单帧原文限制在 64 MiB。更大的数据请按帧分别编解码。使用 `decode` 时，zlib 预置字典流得到 `Status::UnsupportedDictionary`；如有穷举状态分支请补上该项，或要求发送端不带字典。
   - StateMachine 会拒绝自指或间接父层环并抛出 `std::invalid_argument`。使用自定义键时可用 `toDotWith` 显式传入命名函数。
   - SDK 不再安装私有 AES、miniz 头或导出原始 C 名称。改用公开 `LSX_LIB::Crypto` / `LSX_LIB::Compress` 接口；不要在应用中依赖库内三方实现。
4. **选择适合目标的包。** Linux x86_64 SDK 不适用于 ARM 或 Windows；旧发行版先对照包内 `BUILD-INFO.txt` 的运行库要求，不满足则用目标工具链从源码构建。源码包不带仓库中为可选 SQLite 提供的预编译 bin/lib，保留对应声明头及说明；可在目标环境使用同版本 SQLite 开发包。核心构建不新增第三方依赖。

## 预编译 SDK

Linux x86-64、ARMv7 hard-float、AArch64 各提供一份 tar.gz，内含 `liblsx.a` 和 `liblsx.so.0.8.5`。解压请保留 `liblsx.so.3` 和 `liblsx.so` 软链接。Windows x86-64 使用 MinGW-w64 GCC 15.2 UCRT，ZIP 内有 `liblsx.a`、`liblsx_import.dll.a` 和 `liblsx.dll`，运行时需要匹配的 `libstdc++-6.dll` 和 `libgcc_s_seh-1.dll`。

各平台的 SDK 均包含公共头文件和 CMake 配置。将安装目录传给 `CMAKE_PREFIX_PATH`，在 CMake 中用 `find_package(lsx 0.8.5 EXACT CONFIG REQUIRED)` 加载，选用 `lsx::static` 或 `lsx::shared`。Linux 硬件总线和 POSIX IPC 仅在支持的平台上提供。

## 从源码开始

```sh
cmake -S . -B build/verify -DTARGET_TYPE=both -DCMAKE_BUILD_TYPE=Release \
  -DENABLE_TESTS=ON -DBUILD_EXAMPLES=ON
cmake --build build/verify --parallel 2
(cd build/verify && ctest -C Release --output-on-failure -LE '^lan$')
```

只想接入库，先运行[最小示例](examples/quickstart/README.md)，预期输出 `sample_rate_hz=1000`。普通验证排除主动 LAN 测试；回环、IPC 和板卡的条件见[功能覆盖清单](docs/coverage/README.md)。不需要验证程序时，构建配置可省略测试和示例开关。

## 自制 Linux SDK

```sh
JOBS=2 bash scripts/package-linux.sh build/package-linux dist
(cd dist && sha256sum -c liblsx-*.tar.gz.sha256)
```

脚本按随源码附带的清单在隔离目录编译，检查本机 WebSocket 回环、安装后使用公共接口的程序、归档成员及校验值。不需要 root，也不联网发布。维护者可查看[打包与回归说明](scripts/README.md)。

## English summary

The Linux SONAME is `liblsx.so.3`. Rebuild all consumers against a clean v0.8.5 install. WebSocket remains part of DataTransfer in the single liblsx library, with no Boost dependency or separate build flag. See the validation record for tests skipped or not run.
