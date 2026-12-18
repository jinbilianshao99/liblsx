# Windows / Linux 构建、架构检查与上板验证

所有命令从源码根执行。最低 CMake 3.15，编译器要有 C++17、线程与异常支持。使用 CMake 自带生成器即可；Ninja 不是库依赖。每种编译器、架构、运行时和 sysroot 用不同构建目录。编译之后**先核对文件类型，再部署**。

## 1. 平台选择

| 系统与 CPU | 工具链选择 | 默认输出标签 | 能做的验证 |
|---|---|---|---|
| Linux x86-64 | 本机 GCC / Clang | `x86` | 原生运行 |
| Linux i686（32 位） | `toolchains/i686.cmake` | `x86` | 目标机或 QEMU i386 |
| Linux ARM32 例：ARMv7 硬浮点 | `toolchains/arm32.cmake` | `arm32` | 目标机或 QEMU ARM |
| Linux ARM64 | `toolchains/arm64.cmake` | `arm64` | 目标机或 QEMU AArch64 |
| Windows x86 / x64 | Visual Studio 或 `toolchains/mingw.cmake` | `x86` | Windows 目标机，交叉构建可验证 PE 和链接 |
| Windows ARM32 / ARM64 | `toolchains/llvm-mingw.cmake` 的 `armv7` / `aarch64` | `arm32` / `arm64` | 生成对应 PE；部署前验证目标系统是否仍支持该 CPU、桌面 API 与 UCRT |

`COMPILER_TARGET` 只是历史输出名，**不会把 x64 编译器变成 ARM 编译器**。32 位与 64 位 x86 均沿用 `x86`，上一级构建目录应当区分。CMake 日志显示操作系统、处理器和指针位数。Linux 的 I²C/SPI、BRAM、寄存器与 POSIX IPC 并非 Windows API，Windows 不构建 Bus、IpcSocket 和相应示例。Windows 串口用原生设备另验，GPIO 文本文件模拟并不表示提供 Windows 硬件驱动。这里的 ARM 是**有操作系统的目标**，不承诺完整库在裸机 MCU 上工作。LLVM-MinGW 的版本与目标列表请对照[上游项目](https://github.com/mstorsjo/llvm-mingw)。

## 2. Linux 主机

```sh
cmake -S . -B build/linux-x64 -DCMAKE_BUILD_TYPE=Release -DTARGET_TYPE=both -DENABLE_TESTS=ON -DBUILD_EXAMPLES=ON
cmake --build build/linux-x64 --target example_check --parallel 2
cmake --install build/linux-x64 --prefix "$PWD/build/sdk-linux-x64"
file build/linux-x64/x86/shared/liblsx.so.0.9.0
```

`both` 默认同时生成静态库和动态库；示例优先链接静态库。要实测动态链接，请在新构建树使用 `-DTARGET_TYPE=shared`。仅需要库时不传 `ENABLE_TESTS` 与 `BUILD_EXAMPLES`；仅静态库传 `-DTARGET_TYPE=static`。64 位原子依赖先由编译链接探针验证，仅在工具链需要且可链接时才追加系统 `libatomic`。

### 切换到 Linux ARM32 / ARM64 / i686

用与目标系统 ABI 匹配的 C、C++ 编译器和运行库。以下前缀均不含最后的连字符，既可用 PATH 里的命令前缀，也可用绝对路径：

```sh
cmake -S . -B build/linux-arm32 -DCMAKE_TOOLCHAIN_FILE="$PWD/toolchains/arm32.cmake" -DARM32_TOOLCHAIN_PREFIX=arm-linux-gnueabihf -DTARGET_TYPE=both
cmake --build build/linux-arm32 --parallel 2
cmake -S . -B build/linux-arm64 -DCMAKE_TOOLCHAIN_FILE="$PWD/toolchains/arm64.cmake" -DARM64_TOOLCHAIN_PREFIX=aarch64-linux-gnu
cmake --build build/linux-arm64 --parallel 2
cmake -S . -B build/linux-i686 -DCMAKE_TOOLCHAIN_FILE="$PWD/toolchains/i686.cmake" -DI686_TOOLCHAIN_PREFIX=i686-linux-gnu
cmake --build build/linux-i686 --parallel 2
file build/linux-arm32/arm32/shared/liblsx.so.0.9.0 build/linux-arm64/arm64/shared/liblsx.so.0.9.0 build/linux-i686/x86/shared/liblsx.so.0.9.0
```

若编译器自带匹配 sysroot，不要强行设置第二份。需指定时在**首次配置**追加 `-DCMAKE_SYSROOT=/path/to/target-rootfs`，第三方包搜索根还可用 `-DCMAKE_FIND_ROOT_PATH=...`。编译器用于定位工具；sysroot 用于头和库；QEMU 的 `-L` 指向包含目标动态加载器及标准库的目录，三者可能不同。老版 Linaro 工具链可显式传 `-DARM32_TOOLCHAIN_PREFIX=/opt/gcc-linaro-7.5.0-2019.12-x86_64_arm-linux-gnueabihf/bin/arm-linux-gnueabihf`。必须另验该版本的 C++17 支持及板上 libstdc++，不能把新编译器的结果代入旧环境。

如已有 QEMU 用户态模拟与 ARM 目标运行库，可在单独目录注册模拟器。**分号串必须用引号保护**：

```sh
cmake -S . -B build/emu-arm32 -DCMAKE_TOOLCHAIN_FILE="$PWD/toolchains/arm32.cmake" -DENABLE_TESTS=ON -DBUILD_EXAMPLES=ON "-DCMAKE_CROSSCOMPILING_EMULATOR=qemu-arm;-L;/usr/arm-linux-gnueabihf"
cmake --build build/emu-arm32 --parallel 2
(cd build/emu-arm32 && ctest --output-on-failure -LE '^lan$')
```

ARM64 用 `qemu-aarch64;-L;/usr/aarch64-linux-gnu` 和 arm64 工具链，i686 用 `qemu-i386;-L;/usr/i686-linux-gnu` 与 i686 工具链。没有模拟器时，可只构建，然后把 `<标签>/bin/lsx_tests` 和所需动态库放到**匹配的测试板**运行。默认测试不会向局域网主动发送广播或组播。

## 3. Windows

### 在 Windows 上用 Visual Studio 构建

在开发者 PowerShell 中打开源码根。以下为 VS 2022 示例（需相应生成器与已安装的 C++ 组件）。架构可改为 `Win32` 或安装了对应工具的 `ARM64`，每种架构单独建目录：

```powershell
cmake -S . -B build/vs-x64 -G "Visual Studio 17 2022" -A x64 -DBUILD_EXAMPLES=ON -DENABLE_TESTS=ON
cmake --build build/vs-x64 --config Release --parallel 2
Push-Location build/vs-x64
ctest -C Release --output-on-failure -LE "^lan$"
Pop-Location
cmake --install build/vs-x64 --config Release --prefix "$PWD/build/sdk-vs-x64"
```

Win32、x64、ARM64 不是同一 ABI。运行前核对 `dumpbin /headers` 里的 machine 字段；多配置生成器可执行程序通常在 `<标签>/bin/Release/`。MSVC 命令是集成指引，是否实跑请看[本版验证记录](../../docs/VALIDATION-0.9.0.md)。

### 在 Linux 上交叉构建 Windows

MinGW-w64 **POSIX 线程模型**的 GCC 用于桌面 x86。确认 `g++ -v` 对应目标支持标准线程库。以下示例使用 x64；32 位改前缀为 `i686-w64-mingw32` 并换构建目录。

```sh
cmake -S . -B build/win-x64 -DCMAKE_TOOLCHAIN_FILE="$PWD/toolchains/mingw.cmake" -DMINGW_TOOLCHAIN_PREFIX=x86_64-w64-mingw32 -DBUILD_EXAMPLES=ON -DENABLE_TESTS=ON
cmake --build build/win-x64 --parallel 2
file build/win-x64/x86/bin/liblsx.dll build/win-x64/x86/bin/lsx_tests.exe
```

Windows ARM 用 [LLVM-MinGW UCRT](https://github.com/mstorsjo/llvm-mingw/releases/tag/20261215)。`LLVM_MINGW_ROOT` 指向已解压工具链根目录，下面的路径需按实际修改：

```sh
for arch in armv7 aarch64; do
  cmake -S . -B "build/win-$arch" -DCMAKE_TOOLCHAIN_FILE="$PWD/toolchains/llvm-mingw.cmake" -DLLVM_MINGW_ROOT=/opt/llvm-mingw -DLLVM_MINGW_ARCH="$arch" -DBUILD_EXAMPLES=ON -DENABLE_TESTS=ON
  cmake --build "build/win-$arch" --parallel 2
done
file build/win-armv7/arm32/bin/liblsx.dll build/win-aarch64/arm64/bin/liblsx.dll
```

CMake 目标传递 Winsock 与 BCrypt 依赖。手工链接静态库时还要链接系统 `ws2_32` 和 `bcrypt`。程序目录或 PATH 中应有同工具链同架构的运行时 DLL；GCC 的 libstdc++、LLVM 的 libc++ 与 MSVC 不应混用。**能链接 Windows ARM32 产物不代表现代 Windows 能直接运行该程序**。检查宿主 OS 实际支持的 PE 类型、运行时与硬件后再选目标。

## 4. 部署检查单

- [ ] `file`、`readelf -h` 或 `dumpbin /headers` 的格式与位数正确；Linux ARM32 通过 `readelf -A` 再核对浮点 ABI。
- [ ] 安装至新目录，SDK 的头、库、CMake 配置来自同一构建；用 [quickstart](../../examples/quickstart/README.md) 验证消费者。
- [ ] 先跑 `lsx_tests --list` 核对实际用例，再跑离线、回环和模拟测试，分别记录通过、失败和跳过。
- [ ] 板上核实设备权限、物理接口和时序；写 GPIO、总线或寄存器前需选定测试设备及安全参数。使用真实设备前，先在无设备环境看模拟测试的数据是否符合协议。
- [ ] 切换工具链后清理的是本次**构建目录**而非源码。旧程序启动时报 `GLIBCXX_* not found` 时要用匹配板端的 SDK 重编，不能用任意软链接替代。
