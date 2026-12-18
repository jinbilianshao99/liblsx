# LIBLSX 工具库 Checksum 模块使用说明

## 先跑一个可验证的例子

**要做的事：按协议检查数据在传输中是否改变。** 先选定 CRC 类型及初始化参数，用固定向量对照；大数据按序分段更新，再将结果按线协议规定的字节序写出。

从项目根目录执行（先按[入门步骤](../README.md)配置 `build/check`；多配置生成器加 `--config Release` 和 `-C Release`）：

```sh
cmake --build build/check --target example_checksum lsx_tests --parallel 2
(cd build/check && ctest -V -R '^example_checksum$')
```

- **成功时：**看到标准 CRC 对照与 Modbus 低字节在前的打印，分段值应与一次性计算相同。
- **常见问题：**两端结果不同时先比对原始字节、初始值、反射规则、异或值及发送顺序。校验和只能检测错误，不提供身份认证。
- **跟着源码读：**[可执行演示](../../examples/example_checksum.cpp) · [模块断言](../../examples/test_checksum.cpp)。在 Linux x86 单配置构建中可运行 `./build/check/x86/bin/lsx_tests test_checksum.cpp`；其他目标路径见[平台说明](../Platforms/README.md)。


### 先核对协议给出的多项式和线上字节序

把同一向量同时跑过库和设备手册的期望值。示例用 ASCII 字符串 `123456789`，CRC8 应得 `0xF4`，CRC16 Modbus 应得 `0x4B37`，CRC16 CCITT-FALSE 应得 `0x29B1`，CRC32 应得 `0xCBF43926`。可用 `calc()` 一次处理，也可在多次 `update()` 后读 `value()`，处理下一帧前先 `reset()`。

Modbus 将校验值的低字节首先放上总线。对 `0x4B37` 应发送 `37 4B`，可显式用掩码及移位拆字节。 `littleEndian()` 返回交换高低字节后的整数值，适合按高字节、低字节顺序拆分。示例同时验证累加和、补码、异或与 Fletcher16。


## 模块概述

Checksum 提供嵌入式通信最常用的校验算法，纯头文件、零依赖、表驱动（constexpr 生成，无全局初始化、无动态分配）。四种 CRC 支持**增量计算**；sum8、sum8Complement、xor8 和 fletcher16 每次处理完整输入。长度为零可传空指针，否则须提供足够的连续有效字节。命名空间：LSX_LIB::Checksum。

| 算法 | 多项式（实现方向） | 初值 | 输入/输出反射 | 最终异或 | ASCII `123456789` |
|------|------------------|------|---------------|----------|------------------|
| Crc8（SMBUS） | 0x07 正向 | 0 | 否/否 | 0 | 0xF4 |
| Crc16Modbus | 0xA001 反向 | 0xFFFF | 是/是 | 0 | 0x4B37 |
| Crc16CcittFalse（IBM-3740） | 0x1021 正向 | 0xFFFF | 否/否 | 0 | 0x29B1 |
| Crc32（ISO-HDLC） | 0xEDB88320 反向 | 0xFFFFFFFF | 是/是 | 0xFFFFFFFF | 0xCBF43926 |

XMODEM 也用 0x1021，但初值为 0，同样的字符串得到 0x31C3，不能直接用本库的 `Crc16CcittFalse` 替代。按设备文档逐项比对参数，不要仅靠协议族名选择算法。

## 标准向量（均已测试验证）

| 输入 | 算法 | 结果 |
|------|------|------|
| "123456789" | Crc8 | 0xF4 |
| "123456789" | Crc16CcittFalse | 0x29B1 |
| 01 03 00 00 00 01 | Crc16Modbus | 0x0A84（线上为 `84 0A`） |
| "123456789" | Crc32 | 0xCBF43926 |

## 使用方式

```cpp
#include "Checksum/Checksum.h"
using namespace LSX_LIB::Checksum;

// 一次性计算
std::uint32_t crc = Crc32::calc(data, len);

// 增量计算（适合分块收到的帧）
Crc16Modbus c;
c.update(part1, n1);
c.update(part2, n2);
std::uint16_t v = c.value();

// 简单校验
std::uint8_t s = sum8(d, n);
std::uint8_t x = xor8(d, n);
std::uint8_t comp = sum8Complement(d, n);   // 整帧含此字节之和为 0
std::uint16_t f = fletcher16(d, n);
```

## API 参考

每个 CRC 类（Crc8 / Crc16Modbus / Crc16CcittFalse / Crc32）都有：

| 方法 | 说明 |
|------|------|
| reset() | 回到初值 |
| update(data, len) | 增量喂入 |
| value() | 当前校验值 |
| static calc(data, len) | 一次性计算 |

Crc16Modbus 额外提供 `wireBytes()`：得到两字节数组，直接按下标 0、1 发送。兼容函数 `littleEndian()` 总是返回交换高低字节后的整数，不能把该整数的内存当作帧发送。

```cpp
const std::uint8_t request[] = {1, 3, 0, 0, 0, 1};
LSX_LIB::Checksum::Crc16Modbus crc;
crc.update(request, sizeof(request));
const auto wire = crc.wireBytes();  // wire[0] = 0x84，wire[1] = 0x0A
```

## 与 Protocol 组合（帧校验回调）

```cpp
parser.setCheckCallback([](const std::uint8_t* d, std::size_t n) {
    // 约定：最后一字节是前面内容的 CRC8
    if (n == 0) return false;  // 连校验字节也没有
    return LSX_LIB::Checksum::Crc8::calc(d, n - 1) == d[n - 1];
});
```

## 选型建议

- 与 Modbus 设备通信 → Crc16Modbus
- 通用串口二进制协议 → Crc16CcittFalse 或 Crc8
- 与 PC/文件互操作 → Crc32
- MCU 资源极紧、错误检测要求低 → xor8 / sum8（部分错误可互相抵消）

校验用于检错，不提供消息认证。若协议还要求非空载荷，上例应要求至少两字节。
