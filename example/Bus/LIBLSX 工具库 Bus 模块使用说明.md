# LIBLSX 工具库 Bus 模块使用说明（嵌入式 Linux）

## 先跑一个可验证的例子

**要做的事：在 Linux 板上访问 I²C/SPI。** 先运行注入文件描述符的模拟例子，再核对设备节点、地址、SPI 模式与速率；读写都要检查返回状态和实际字节数。

从项目根目录执行（先按[入门步骤](../README.md)配置 `build/check`；多配置生成器加 `--config Release` 和 `-C Release`）：

```sh
cmake --build build/check --target example_bus lsx_tests --parallel 2
(cd build/check && ctest -V -R '^example_bus$')
```

- **成功时：**看到“I2C 寄存器、数据块和 SPI 传输验证通过”。这里只验证软件行为，不改变真实设备。
- **常见问题：**Windows 不构建此模块。上板前核对 7 位地址、字节序和权限；close() 不负责强制取消进行中的阻塞事务。
- **跟着源码读：**[可执行演示](../../examples/example_bus.cpp) · [模块断言](../../examples/test_bus.cpp)。在 Linux x86 单配置构建中可运行 `./build/check/x86/bin/lsx_tests test_bus.cpp`；其他目标路径见[平台说明](../Platforms/README.md)。


### Linux 专项验证（另一套构建目录）

在 liblsx 根目录配置并构建后，可单独运行本模块的示例和边界用例。返回非零表示验证失败。

```bash
cmake -S . -B build/examples -DBUILD_EXAMPLES=ON
cmake --build build/examples --target example_bus lsx_tests
(cd build/examples && ctest --output-on-failure -R '^example_bus$')
./build/examples/x86/bin/lsx_tests test_bus.cpp
```

[可运行源码](../../examples/example_bus.cpp) · [验证入口和环境要求](../../examples/README.md)

### 先用模拟设备，再接板卡

`I2cBus` 的从机地址是 7 位地址。用 `writeRegister8/readRegister8` 访问 8 位寄存器地址，用 `writeRegister16/readRegister16` 访问 16 位地址，用 `readBlock/writeBlock` 传递连续字节。 `SpiBus` 用 `setMode()/setBitsPerWord()/setSpeedHz()/setLsbFirst()` 配置模式、位宽、速率和位序，再用 `transfer()` 收发同长度数据。每次先检查 `isOk()`，失败读取 `error()`。

示例通过 socketpair 注入 fd，模拟端预先准备响应，并逐字节核对库发出的地址和数据。自动验证覆盖寄存器、块、探测及 SPI 传输，也检查错误参数和关闭行为。真实设备 ioctl、I²C 硬件探测、SPI 时钟和连线需在目标板确认。用设备数据手册给出的安全测试寄存器及 SPI 回环夹具进行读写验证。


## 模块概述

Bus 模块封装 Linux 用户态最常用的两种板级总线：**I2C**（/dev/i2c-N）与 **SPI**（/dev/spidevX.Y）。面向嵌入式 Linux，通过标准 ioctl 与字符设备交互，无需内核模块或额外库。

命名空间：LSX_LIB::Bus。

| 组件 | 设备节点 | 底层机制 |
|------|----------|----------|
| I2cBus | /dev/i2c-1 等 | I2C_RDWR ioctl（复合消息） |
| SpiBus | /dev/spidev0.0 等 | SPI_IOC_MESSAGE ioctl（全双工） |

设计要点：RAII 管理 fd；打开、配置和传输返回 Result（系统调用错误含 errno）；单次操作有锁，多步操作需由调用方协调；**可注入 fd**——构造时传入已打开的 fd 即可在无真实硬件的 CI 中验证上层逻辑。

## 构建与引入

```cmake
target_link_libraries(your_app PRIVATE lsx_static)
```

只需 #include "Bus/Bus.h"。依赖 Linux 内核头（linux/i2c-dev.h、linux/spi/spidev.h），标准嵌入式 Linux 工具链都自带。

## I2cBus 使用说明

```cpp
#include "Bus/Bus.h"
#include <iostream>

// 仅供已核对寄存器表、允许读写这些地址的设备使用。
void i2cExample() {
    LSX_LIB::Bus::I2cBus i2c("/dev/i2c-1", 0x48);
    auto check = [](const auto& r) {
        if (r.isErr()) std::cerr << r.error() << std::endl;
        return r.isOk();
    };
    if (!check(i2c.open())) return;
    auto temp = i2c.readRegister8(0x00);
    if (!check(temp)) return;
    std::cout << "寄存器 = " << int(temp.value()) << std::endl;
    if (!check(i2c.writeRegister8(0x01, 0x80))) return;
    if (!check(i2c.writeRegister16(0x1234, 0xAB))) return;
    auto v = i2c.readRegister16(0x1234);
    if (!check(v)) return;
    auto block = i2c.readBlock(0x00, 16);
    if (!check(block)) return;
    if (!check(i2c.writeBlock(0x10, {0x01, 0x02, 0x03}))) return;
    // 只有器件支持零长度写探测时，才使用 i2c.probe()。
}
```

### API 参考（I2cBus）

| 方法 | 返回 | 说明 |
|------|------|------|
| open() / close() / isOpen() | Result/void/bool | 设备生命周期 |
| writeRegister8(reg, value) | Result&lt;void&gt; | 8 位地址 + 1 字节 |
| readRegister8(reg) | Result&lt;uint8_t&gt; | 8 位地址读 1 字节 |
| writeRegister16 / readRegister16 | 同上 | 16 位大端地址，如 0x1234 发送 12 34 |
| writeRegister16LE / readRegister16LE | 同上 | 16 位小端地址，如 0x1234 发送 34 12，仍读写 1 字节数据 |
| readBlock(reg, len) / writeBlock(reg, data) | Result | 读 1～8192 字节，写 1～8191 字节载荷（另有一字节地址） |
| writeRaw / readRaw | Result | 无寄存器地址；读 1～8192 字节，写 1～65535 字节；驱动可能另有限制 |
| probe() | bool | 从机探测 |

时序说明：寄存器读用 I2C_RDWR 组合消息，先写地址，再读数据；寄存器写把地址和数据放在同一消息。只有驱动报告所有消息完成才算成功。若部分完成，错误会列出期望数和完成数；写入可能已生效，库不会自动重发。打开节点成功不等于从机应答。

**地址低字节在前的器件**：如果数据手册要求先发低字节，再重复起始（Repeated START）后读取数据，用 `auto value = i2c.readRegister16LE(0x1234);`，先判断 `value.isOk()` 再读取 `value.value()`。它与大端版本一样，只提交一次 `I2C_RDWR`：第一条消息写地址，第二条消息读 1 字节。写入时用 `i2c.writeRegister16LE(0x1234, 0xAB)`，同样要检查结果。这里的 16 位指地址长度，不是数据长度。

`writeRaw()` 加 `readRaw()` 是两笔独立事务，中间可出现 STOP，外面再加互斥锁也不会变成组合读。只有器件明确允许分离事务时才可这样用。

## SpiBus 使用说明

```cpp
#include "Bus/Bus.h"
#include <iostream>

void spiExample() {
    LSX_LIB::Bus::SpiBus spi("/dev/spidev0.0");
    auto check = [](const auto& r) {
        if (r.isErr()) std::cerr << r.error() << std::endl;
        return r.isOk();
    };
    if (!check(spi.open())) return;
    if (!check(spi.setMode(0)) || !check(spi.setBitsPerWord(8))) return;
    if (!check(spi.setSpeedHz(1000000)) || !check(spi.setLsbFirst(false))) return;
    auto rx = spi.transfer({0x01, 0x02, 0x03, 0x04});
    if (!check(rx)) return; // rx.value() 是 MISO 同时采到的数据
    if (!check(spi.write({0xAA, 0xBB}))) return;
    auto buf = spi.read(16);
    if (!check(buf)) return;
}
```

### API 参考（SpiBus）

| 方法 | 说明 |
|------|------|
| open() / close() / isOpen() | 设备生命周期 |
| setMode(0..3) / mode() | SPI 模式（CPOL/CPHA 组合） |
| setBitsPerWord / setSpeedHz / setLsbFirst | 位宽/时钟/位序配置 |
| speedHz() | 兼容的 int 查询：失败为 -1，配置值超过 INT_MAX 时返回 INT_MAX |
| speedHzExact() | Result&lt;uint32_t&gt;，保留完整的速率配置值（Hz），不是时钟实测值 |
| transfer(tx) | 非空全双工，返回 Result&lt;vector&lt;uint8_t&gt;&gt; |
| write(tx) / read(len) | 仅发 / 仅读。read 接受 1～4096 字节，真实设备由驱动发零 |

实际设备默认沿用当前位宽及速率（重新打开后也如此），可用 `transfer(tx, speed_hz)` 临时覆盖这一笔速率。`mode()` 只返回 CPOL/CPHA，`setMode()` 不会清除其他模式位。`transfer` 和 `write` 不接受空数据；长度须能由 Linux 传输返回值表示，驱动上限可能更低。库不自动拆包，以免改变片选时序。

## 可注入 fd（测试用）

```cpp
#include "Bus/Bus.h"
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
void injectedExample() {
    int fds[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, fds) != 0) return;
    const timeval timeout{2, 0};
    for (int fd : fds) {
        if (setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) ||
            setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout))) {
            close(fds[0]);
            close(fds[1]);
            return;
        }
    }
    {
        LSX_LIB::Bus::I2cBus test_bus(fds[0], 0x50, false);
        if (test_bus.open().isOk()) { /* 模拟端可用 fds[1] 应答 */ }
    }
    close(fds[0]);
    close(fds[1]);
}
```

真实设备走 ioctl，注入 fd 走流式读写。socket 发送使用 `MSG_NOSIGNAL`；对管道写入只在当前线程临时屏蔽 SIGPIPE，不修改进程的信号处理器。对端不再接收时检查 `Result` 的错误，例如 EPIPE；短写不自动重发。双向交互请使用 socketpair，单根 pipe 只适合单方向测试。

注入的 SPI 只写不等回包、只读不发占位字节，全双工才先写再读。注入对象关闭后不能再次打开，需重新构造；own=false 时 fd 仍由调用方关闭，在对象使用期间必须保持有效。模拟成功不表示真实硬件已验收。

**关闭不会取消传输**：两个类的 `close()` 都要等当前持锁的读写结束。如果对端一直不回包又没有超时，关闭也可能一直等待。上例给每次 socket 收发设置 2 秒超时，这不是整笔事务的总时限。收尾时先停止发起新请求，让模拟端补齐响应或在**对端**执行 `shutdown(fds[1], SHUT_RDWR)`，等待工作线程退出后再关闭总线、释放借用的 fd。不要在其他线程直接关闭总线仍在使用的 fd，也不要让对象在调用期间析构。

## 常见错误用法与规避

1. **忘记检查 Result**：不要在 Err 状态访问 value()，用 isOk() 或 valueOr()。
2. **7 位地址写成 8 位**：构造函数要 7 位从机地址（0x03~0x77），不要传含 R/W 位的 8 位值。
3. **16 位寄存器字节序**：默认大端；小端地址用 writeRegister16LE/readRegister16LE，不能用两次裸操作代替组合读。
4. **SPI 模式不匹配**：mode 0~3 必须与从设备 datasheet 一致，否则数据全错。
