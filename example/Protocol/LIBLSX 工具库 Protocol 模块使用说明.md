# LIBLSX 工具库 Protocol 模块使用说明

## 先跑一个可验证的例子

**要做的事：从串口或 TCP 字节流恢复完整消息。** 给 FrameParser 设置最大帧长、帧头，并选择帧尾或长度模式；注册回调后分批 feed，按计数检查接收和拒绝。

从项目根目录执行（先按[入门步骤](../README.md)配置 `build/check`；多配置生成器加 `--config Release` 和 `-C Release`）：

```sh
cmake --build build/check --target example_protocol lsx_tests --parallel 2
(cd build/check && ctest -V -R '^example_protocol$')
```

- **成功时：**演示输出长度帧接收数和 extractFrames 结果；测试包含半包、粘包、转义及超长后同步。
- **常见问题：**最大帧长包括帧头和解码后的字段。回调中的视图只在该次回调有效；异步使用须先复制。没有同步帧头时不能可靠地从任意噪声恢复。
- **跟着源码读：**[可执行演示](../../examples/example_protocol.cpp) · [模块断言](../../examples/test_protocol.cpp)。在 Linux x86 单配置构建中可运行 `./build/check/x86/bin/lsx_tests test_protocol.cpp`；其他目标路径见[平台说明](../Platforms/README.md)。


### 先把协议画成字节布局

| 帧格式 | 配置 | 适用场景 |
|---|---|---|
| 帧头 + 内容 + 帧尾 | `setHeader()`、`setEnder()` | 有固定结束符的串口协议 |
| 帧头 + 长度字段 + 后续数据 | `setHeader()`、`setLengthField(offset, bytes)` | 载荷包含任意字节的协议 |
| 内容可能包含帧尾字节 | 帧尾模式下配置 `setEscapeByte()` | 发送端和接收端采用同一套转义规则 |

从套接字收到的实际字节数作为 `feed(data, length)` 的长度。帧回调中的指针借用解析器缓冲，需要长久保存时在回调内复制。异常长度和校验失败可用 `framesRejected()` 观察。 `reset()` 清掉未完成帧，保留统计。示例验证半帧续传、粘包、校验失败和批量提取，专项用例验证噪声、转义和长度边界。


## 模块概述

Protocol 提供通用**流式帧解析**：从串口/总线收到的杂乱字节流中，按"帧头 + 帧尾"或"帧头 + 长度字段"切出完整帧，天然处理粘包与半包。

命名空间：LSX_LIB::Protocol。header + 单个 .cpp，构造时按最大帧长分配内部缓冲，配置帧头还会分配前缀表。普通解析复用帧缓冲，批量提取、回调自身及嵌套输入可能另行分配。

| 组件 | 用途 |
|------|------|
| FrameParser | 状态机驱动的逐字节帧解析器 |
| extractFrames() | 无状态批量提帧 |

## 快速上手

```cpp
#include "Protocol/FrameParser.h"

LSX_LIB::Protocol::FrameParser parser(4096);
parser.setHeader({0xAA, 0x55});
parser.setEnder({0x0D, 0x0A});
parser.onFrame([](const std::uint8_t* frame, std::size_t len) {
    const std::uint8_t* content; std::size_t n;
    if (LSX_LIB::Protocol::FrameParser::contentOf(frame, len, 2, 2, &content, &n))
        handle(content, n);
});
for (auto b : recv_bytes) parser.feed(b);
```

## 帧配置方式

**帧头 + 帧尾**：setHeader({0xAA,0x55}) + setEnder({0x0D,0x0A})。帧头部分匹配会自动回退：流里出现 AA AA 55 仍能正确命中 AA 55。

**帧头 + 长度字段**（变长帧，无帧尾）：setLengthField(0, 1) 表示帧头后第 0 字节起、1 字节小端长度；长度值表示"长度字段之后的字节数"，支持 1/2/4 字节小端。

**转义字节**：setEscapeByte(0x1B)，载荷中出现帧尾字节时先发转义字节；转义字节本身不入帧，其后一字节原样入帧且不参与帧尾判断。

**校验回调**：setCheckCallback(cb) 收到帧头之后、帧尾之前的内容，返回 false 则丢弃该帧。可直接配合 Checksum 模块。

## 状态机与边界行为

| 场景 | 行为 |
|------|------|
| 帧头前噪声 | 忽略直到匹配帧头 |
| 帧头部分匹配失配 | 回退重新匹配，不吞字节 |
| 半包（分多次 feed） | 缓冲保留，补齐后成帧 |
| 粘包（一次多帧） | 连续触发多次 onFrame |
| 超长帧 | 丢弃、重置、rejected+1 |
| 校验失败 | 丢弃、rejected+1 |

回调在 `feed()` 的调用线程同步执行，同一实例不能由多个线程同时操作。

- **成帧回调**：分发前已计入 `framesAccepted()` 并重置当前帧。回调中可以再次 `feed/reset`，嵌套输入先于外层剩余字节处理，半帧会保留；当前帧的指针在本次回调返回前有效。每层嵌套输入可能新分配一个最大帧缓冲，嵌入式系统应限制递归深度。更换或清空回调请在成帧回调退出后进行。
- **校验回调**：只读取传来的字节，不要再次调用同一解析器的 `feed/reset` 或修改配置。分隔符模式下内容长度可能为 0；长度字段模式传入帧头之后的全部数据，包含长度字段。
- **异常处理**：校验抛异常会丢弃候选帧并增加拒绝计数；成帧回调抛异常不撤销已接受的计数，也不会回滚嵌套输入。两者的异常都传播给调用方，批量 `feed` 不会自动继续。需要精确跟踪未处理部分时逐字节提交。

## API 参考

| 方法 | 说明 |
|------|------|
| setHeader / setEnder | 帧头、帧尾各建议不超过 8 字节，并非硬限制；解码后的整帧必须放得进构造时指定的缓冲 |
| setEscapeByte / disableEscape | 转义配置 |
| setLengthField(offset, bytes) | 长度字段模式 |
| setCheckCallback / onFrame | 校验与成帧回调；`setCheckCallback({})` 清空校验，`clearFrameCallback()` 清空成帧回调，`onFrame({})` 不替换原回调 |
| feed(byte) / feed(data, len) | 喂入字节流 |
| reset / pending / framesAccepted / framesRejected | 状态与统计 |
| static contentOf(...) | 去掉头尾取内容区间 |

批量提帧：`extractFrames(data, len, header, ender, frames)` 返回末尾未成帧的字节数，包含只收到一部分的帧头。把这段尾部原样拼到下一批开头，已成帧的部分不要重复提交。这个便捷函数仅按帧头、帧尾拆帧；需要转义或校验时，请像下例一样复用同一个 `FrameParser`。

## 与 Serialize / Checksum 组合

假设两端约定：帧头 `AA 55`，内容是 2 字节小端采样值和 1 字节异或校验码，帧尾 `0D 0A`。例如采样值 `0x0A0D` 的两个字节正好是 `0D 0A`。如果直接发送，接收端会把数据当成帧尾。

1. **发送端**先对原始 2 字节求异或，再逐字节处理采样值和校验码。遇到 `1B`、`0D` 或 `0A`，在原字节前插入 `1B`。真正的帧头、帧尾不转义。
2. **接收端**用 `setEscapeByte(0x1B)` 还原内容，检查长度和校验码，再读出采样值。

因此，`0x0A0D` 的线上字节是 `AA 55 1B 0D 1B 0A 07 0D 0A`。这是示例双方约定的格式，不是库的默认行为。对接已有设备时不能单方面开启转义；若双方采用长度字段定帧，请按该协议配置。

```cpp
#include "Protocol/FrameParser.h"
#include "Checksum/Checksum.h"
#include "Serialize/Serialize.h"
#include <cstdint>
#include <functional>
#include <vector>

std::vector<std::uint8_t> encodeSample(std::uint16_t sample) {
    LSX_LIB::Serialize::BinaryWriter body(3);
    body.writeU16(sample);
    body.writeU8(LSX_LIB::Checksum::xor8(body.data().data(), body.size()));

    std::vector<std::uint8_t> wire = {0xAA, 0x55};
    for (auto b : body.data()) {
        if (b == 0x1B || b == 0x0D || b == 0x0A) wire.push_back(0x1B);
        wire.push_back(b);
    }
    wire.push_back(0x0D);
    wire.push_back(0x0A);
    return wire;
}

void configure(LSX_LIB::Protocol::FrameParser& parser,
               std::function<void(std::uint16_t)> onSample) {
    parser.setHeader({0xAA, 0x55});
    parser.setEnder({0x0D, 0x0A});
    parser.setEscapeByte(0x1B);
    parser.setCheckCallback([](const std::uint8_t* d, std::size_t n) {
        return n == 3 && LSX_LIB::Checksum::xor8(d, 2) == d[2];
    });
    parser.onFrame([onSample](const std::uint8_t* f, std::size_t n) {
        const std::uint8_t* body; std::size_t len;
        if (!LSX_LIB::Protocol::FrameParser::contentOf(f, n, 2, 2, &body, &len)
            || len != 3) return;
        LSX_LIB::Serialize::BinaryReader r(body, len - 1);  // 不含校验字节
        const auto sample = r.readU16();
        if (r.fail() || r.remaining() != 0) return;
        onSample(sample);
    });
}
```

在上面的代码后追加以下入口即可做内存回环自测，不需要串口或网络。所有 65,536 个采样值都应各收到一次，顺序一致，程序退出码为 0。

```cpp
int main() {
    std::uint32_t received = 0;
    bool inOrder = true;
    LSX_LIB::Protocol::FrameParser parser(7);  // 容量按去掉转义前缀后的整帧计算
    configure(parser, [&](std::uint16_t sample) {
        if (sample != received) inOrder = false;
        ++received;
    });
    for (std::uint32_t i = 0; i < 65536; ++i) {
        const auto wire = encodeSample(static_cast<std::uint16_t>(i));
        for (auto b : wire) parser.feed(b);  // 转义前缀与后续字节可以分开到达
    }
    return inOrder && received == 65536 && parser.framesRejected() == 0
           && parser.pending() == 0 ? 0 : 1;
}
```

## 常见错误用法与规避

1. 回调里做重活会阻塞 feed 调用方，重逻辑投递线程池。
2. 粘包会触发多次回调，回调要能重入。
3. 帧尾字节出现在载荷里时启用转义，或改用长度字段模式。
4. UDS/TCP 是字节流协议，必须靠本模块分帧，不要假设一次 receive 就是一帧。

## 帧长边界与批量接收（0.9.0）

`FrameParser parser(4)` 配置帧头 `AA`、帧尾 `EE`。输入 `AA 01 02 03 | AA 2A EE` 后，未终止的前一帧占满 4 字节，后一个 `AA` 仍是新帧头：拒绝 1 帧、接受 1 帧、待处理 0 字节。正好在第 4 字节正常结束的帧不丢弃。无帧头时没有同步标记，保留旧的溢出丢弃策略。

批量 `feed(data,len)` 与逐字节回调顺序相同；未开启转义、未开启长度模式、帧尾为一或两字节时，会按连续区间复制普通载荷。帧头、候选帧尾、跨块前缀和回调仍经逐字节状态机。回调内若要异步持有数据，应先复制。`nullptr` 输入视作没有新字节。参见 [分块对照测试](../../examples/test_protocol.cpp) 和 [性能说明](../../benchmarks/README.md)。
