# LIBLSX 工具库 Serialize 模块使用说明

## 先跑一个可验证的例子

**要做的事：把结构化数据变成稳定的字节协议。** 用 BinaryWriter 按约定顺序写入字段，再由 BinaryReader 以相同类型和顺序读取；每批读完检查 fail()。裸字节序读写可用 Endian.h。

从项目根目录执行（先按[入门步骤](../README.md)配置 `build/check`；多配置生成器加 `--config Release` 和 `-C Release`）：

```sh
cmake --build build/check --target example_serialize lsx_tests --parallel 2
(cd build/check && ctest -V -R '^example_serialize$')
```

- **成功时：**正常数据读取成功；演示故意提供的截断 varint 会令 fail 置位，此处是预期行为。
- **常见问题：**数值 0 也可能是合法数据，不能据此判断读失败。不要直接传输 C++ 结构体的内存布局，避免填充、对齐和字节序差异。
- **跟着源码读：**[可执行演示](../../examples/example_serialize.cpp) · [模块断言](../../examples/test_serialize.cpp)。在 Linux x86 单配置构建中可运行 `./build/check/x86/bin/lsx_tests test_serialize.cpp`；其他目标路径见[平台说明](../Platforms/README.md)。

另见 [无堆分配接收与字节序实战](../Embedded/README.md) 和 [回绕、边界与字节序测试](../../examples/test_embedded.cpp)。

### 先约定字段和读取顺序

`BinaryWriter` 将数值和字符串写入字节向量。固定布局需让读者按同样的顺序调用对应的 `read*`。定宽多字节值使用小端。小整数用 `writeVarint()`，有符号且绝对值较小的整数用 `writeVarintZZ()`。文本和二进制使用长度前缀，二进制可以包含零字节。

`BinaryReader` 借用输入内存。读完前保持原字节向量存活且不修改，不要移动或清空持有它的写入器。把 `fail()/error()` 与读到的数值一起判断，零值可能是合法字段。可扩展协议用稳定的字段编号和 `WireType`，接收端核对已知 tag 的类型和数值范围后再取值，按协议约定跳过未知 tag。示例覆盖全部定宽类型、浮点、布尔、varint、字节串、TLV 及截断输入。


---

## 目录

1. [模块概述](#模块概述)
2. [编码约定](#编码约定)
3. [模块架构](#模块架构)
4. [BinaryWriter 使用说明](#binarywriter-使用说明)
5. [BinaryReader 使用说明](#binaryreader-使用说明)
6. [TLV 字段与协议演化](#tlv-字段与协议演化)
7. [与 DataTransfer 的组合模式](#与-datatransfer-的组合模式)
8. [常见错误用法与规避](#常见错误用法与规避)

---

## 模块概述

Serialize 提供轻量二进制编解码工具，面向嵌入式设备间通信协议（配合 DataTransfer
使用）。header-only，零第三方依赖。

核心特性：

* **小端固定宽度**：U8/U16/U32/U64/I*/F32/F64/bool
* **varint（LEB128）**：小数值只占 1 字节；zigzag 变体让小负数同样紧凑
* **字符串/字节数组**：varint 长度前缀，二进制安全（允许内嵌 0x00）
* **TLV 字段**：对齐 protobuf wire format，天然支持未知字段跳过（协议演化）
* **格式错误处理**：越界或无效编码置 fail 标志；分配内存失败仍可能抛出标准异常

## 编码约定

| 数据 | 编码 |
|------|------|
| 多字节整数 | 小端，与主机内存顺序无关 |
| varint | LEB128，每字节低 7 位数据 + 最高位续传标志 |
| 有符号 varint | zigzag 变换后按无符号 varint 编码 |
| 字符串/字节串 | varint 长度前缀 + 原始字节（无 NUL 结尾） |
| TLV 字段 | varint(tag<<3 \| wire_type) + 载荷 |
| TLV 载荷 | Varint=变长；Fixed32/Fixed64=定长无前缀；LengthDelimited=长度前缀 |

跨平台注意：`readU32`、`writeU32` 等数值接口已经处理小端线序，即使在大端平台也不要再次交换。浮点编解码要求 IEEE-754 的 32 位 float 和 64 位 double，且整数和浮点的宿主字节序一致。原始字节接口不转换端序。

---

## 模块架构

```
Include/Serialize/
├── Serialize.h         # BinaryWriter + BinaryReader 全部实现（header-only）
└── lsx_serialize.h     # 便利头文件
```

命名空间：`LSX_LIB::Serialize`。

---

## BinaryWriter 使用说明

```cpp
#include "Serialize/Serialize.h"

LSX_LIB::Serialize::BinaryWriter w(256);   // 预留容量，减少扩容

// 固定宽度整数（小端）
w.writeU8(0xAB);
w.writeU16(0x1234);
w.writeU32(0xDEADBEEF);
w.writeU64(0x0123456789ABCDEFull);
w.writeI32(-123456789);
w.writeF32(25.5f);
w.writeF64(2.718281828);
w.writeBool(true);

// varint（小数值省字节）
w.writeVarint(42);          // 1 字节
w.writeVarintZZ(-1);        // zigzag 有符号，1 字节

// 字符串与字节数组（varint 长度前缀）
w.writeString("hello");
w.writeBytes(raw_data, raw_len);

// TLV 字段（tag + 线路类型 + 载荷）
w.writeField(1, std::uint64_t(123));
w.writeField(2, std::string("value"));

// 取出结果
const auto bytes = w.data();  // 拷贝后可独立保存
w.clear();                   // 如果改用 const auto&，务必使用完毕再 clear
```

---

## BinaryReader 使用说明

**先确定谁保管字节**。如果写入器有名字且在读取期间保持不变，直接用 `BinaryReader r(w.data());`，不会复制字节。若工厂函数 `makeWriter()` 按值返回写入器，先保存结果，再开始读取：

```cpp
auto bytes = makeWriter().data();  // 临时写入器移出向量；const 右值则复制
LSX_LIB::Serialize::BinaryReader reader(bytes);  // bytes 必须活到读取结束
```

直接写 `BinaryReader reader(makeWriter().data());` 会在编译期被拒绝。不要改用临时向量的裸指针绕过检查。

与 BinaryWriter 对称。**格式错误置 fail 标志**，后续读取返回零值或空值；使用结果前检查状态。读取字符串、字节串和完整 TLV 的变长载荷时，容器分配失败等异常仍会传播。禁止直接从临时向量构造 Reader；从指针借用时也须自行保证缓冲区未被释放、清空或改写。

```cpp
// 单独演示 id、name、value 三个字段，不能与上节不同布局混读。
LSX_LIB::Serialize::BinaryWriter record;
record.writeU32(42);
record.writeString("sensor");
record.writeVarintZZ(-5);
LSX_LIB::Serialize::BinaryReader r(record.data());

std::uint32_t id = r.readU32();
std::string name = r.readString();
auto value = r.readVarintZZ();

if (r.fail()) {
    // 包损坏/截断/格式错误 —— 统一在此处理
    // r.error() 可区分 OutOfBounds / LengthOverflow / BadWireType
}
```

游标控制：

```cpp
r.pos();        // 当前读取偏移
r.remaining();  // 剩余可读字节数
r.skip(n);      // 跳过 n 字节（越界置 fail）
```

---

## TLV 字段与协议演化

私有 TLV 按 `varint(tag << 3 | wire_type)` 编码键，保留 `0..UINT32_MAX` 全部编号；编号过大时读取报告 `TagOverflow`。这不是完整的 protobuf 实现。若要对接，应按对方 schema 使用编号 1 到 536870911，避开 19000 到 19999 及对端的保留编号，确认类型、符号编码也相同。

**简单方式**：`readField()` 一次读取整个字段，包括复制变长载荷；`readFieldLimited(4096)` 在复制前限制变长载荷为 4096 字节。超出调用者设置的上限时读端报告 `FieldTooLarge`。固定宽度及 varint 不受此限。

**低分配方式**：先读取字段头，对每个字段头只调用一次读取载荷或跳过载荷的操作。不认识的标签就地跳过，不分配该字节串。

```cpp
#include "Serialize/Serialize.h"

bool parseRecord(const std::uint8_t* data, std::size_t n,
                 std::uint32_t& device_id, std::string& unit) {
    using namespace LSX_LIB::Serialize;
    BinaryReader r(data, n);
    std::uint32_t id = 0;
    std::string name;
    bool gotId = false, gotUnit = false;
    while (r.remaining() > 0) {
        const auto h = r.readFieldHeader();
        if (r.fail()) return false;
        if (h.tag != 1 && h.tag != 2) {
            if (!r.skipFieldPayload(h, 4096)) return false;
            continue;
        }
        if ((h.tag == 1 && h.type != WireType::Varint) ||
            (h.tag == 2 && h.type != WireType::LengthDelimited)) return false;
        const auto f = r.readFieldPayload(h, 128);
        if (r.fail()) return false;
        if (h.tag == 1) {
            if (f.varint > UINT32_MAX) return false;
            id = static_cast<std::uint32_t>(f.varint);
            gotId = true;
        } else {
            name.assign(f.bytes.begin(), f.bytes.end());
            gotUnit = true;
        }
    }
    if (!gotId || !gotUnit) return false;
    device_id = id;
    unit = std::move(name);
    return true;
}
```

以上读取方兼容写入 `w.writeField(1, std::uint64_t{42}); w.writeField(2, std::string("degC"));` 的旧消息，也兼容末尾新增 `w.writeField(3, std::uint64_t{7});` 的新消息。对于大量未知字段，应在帧层另设总字节数和字段数量预算。

字段类型对应：

| 写入重载 | wire_type | 读取侧 |
|----------|-----------|--------|
| `writeField(tag, uint64)` | Varint | `f.varint` |
| `writeField(tag, int64)` | Varint（zigzag） | `BinaryReader::decodeZigZag(f.varint)`，不再推进游标 |
| `writeField(tag, string)` | LengthDelimited | `f.bytes` |
| `writeField(tag, WireType::Fixed32, ptr, 4)` | Fixed32 | `f.varint` 低 32 位 |
| `writeField(tag, WireType::Fixed64, ptr, 8)` | Fixed64 | `f.varint` |

以上 `f` 均来自 `readField()` 或 `readFieldPayload()`。只有直接读取独立的 `writeVarintZZ` 数据时才用 `readVarintZZ()`。直接发送定宽数值可用 `writeFixed32Field(tag, value)`、`writeFixed64Field(tag, value)`。原始 `writeField` 要求 Fixed32、Fixed64 分别提供 4、8 个小端字节，Varint 传一整个预编码整数，LengthDelimited 传不含长度前缀的字节。原始参数不合约定时在写键前抛出 `std::invalid_argument`。非零长度须保证源区间有效；Writer 从自身已写内容再次追加时会先复制源区间。

---

## 与 DataTransfer 的组合模式

TCP 不保证一条消息一次接收。以下以两字节小端长度 + 消息体为例（长度值不含长度字段，整帧至多 512 字节）。代码放在上面的 `parseRecord` 后；使用 `Protocol` 时须链接库。为每条连接保留一个解析器，在接收循环外配置一次。连接结束或协议拒收后不要把旧解析器复用到新连接。

```cpp
#include "Protocol/FrameParser.h"
#include "DataTransfer/TcpClient.h"

bool sendRecord(LSX_LIB::DataTransfer::TcpClient& tcp) {
    LSX_LIB::Serialize::BinaryWriter msg;
    msg.writeField(1, std::uint64_t{42});
    msg.writeField(2, std::string("degC"));
    if (msg.size() > 510) return false;
    LSX_LIB::Serialize::BinaryWriter packet;
    packet.writeU16(static_cast<std::uint16_t>(msg.size()));
    for (auto b : msg.data()) packet.writeU8(b);
    return tcp.send(packet.data().data(), packet.size());
}

void configureRecords(LSX_LIB::Protocol::FrameParser& parser) {
    parser.setLengthField(0, 2);
    parser.onFrame([](const std::uint8_t* frame, std::size_t n) {
        if (n < 2 || n > 512) return;
        std::uint32_t id; std::string unit;
        if (!parseRecord(frame + 2, n - 2, id, unit)) return;
        // 完整记录，使用 id 和 unit
    });
}

// 调用前建立连接，创建 FrameParser parser(512)，调用 configureRecords(parser)。
bool receiveOnce(LSX_LIB::DataTransfer::TcpClient& tcp,
                 LSX_LIB::Protocol::FrameParser& parser) {
    std::uint8_t buf[512];
    const int n = tcp.receive(buf, sizeof(buf));
    if (n < 0) return false;   // 接收错误
    if (n == 0) return false;  // 旧接口超时/EOF 不区分；示例选择停止该连接
    for (int i = 0; i < n; ++i) {
        parser.feed(buf[i]);
        if (parser.framesRejected()) return false;  // 超长后停止该连接
    }
    return true;              // 可能刚收了半帧，也可能已分发多帧
}
```

发送或接收返回 false 时停止使用本连接，按业务策略关闭并处理失败；不要假设发送失败意味着对端什么都没收到。连接结束时 `pending() != 0` 表示还有半帧，不应将它提交给业务。

与 PacketHeader 组合建议：先写消息类型 varint，再写 TLV 字段——
接收方先读类型再决定如何解析后续字段。

---

## 常见错误用法与规避

### 1. 读写方式不对称

```cpp
// 错误：写用 writeString（带长度前缀），读用 readBytes（也读长度前缀）但语义不同
w.writeString(s);           // varint(len) + bytes
// r.readBytes() 读到的内容正确，但更清晰的对称是 r.readString()

// 正确：写 X 用读 X 读
w.writeString(s);  →  r.readString();
w.writeBytes(v);   →  r.readBytes();
```

### 2. 大端平台直接解释字节

定宽整数由数值接口处理小端线序。在大端平台上也不要对 `readU32()` 等的返回值再做转换。原始 TLV 字节仍需由调用者按线上顺序提供。

### 3. 对不可信输入信任长度前缀

```cpp
// readString/readBytes 内部已做长度 vs 剩余字节校验，越界置 fail 返回空
// 但不要在 fail 后继续"信任"后续读取值——统一在最后检查 r.fail()
```

### 4. 混用 wire type

`readField()` 按消息中的类型码解码，不知道应用为每个 tag 约定的类型。它识别 0（Varint）、1（Fixed64）、2（LengthDelimited）和 5（Fixed32）。不支持的类型码才会触发 `BadWireType`。

例如，发送端把 tag=1 写成 Varint，而接收端约定它是字符串。只要编码合法，读端就能从 `f.varint` 取到数值，`f.bytes` 为空，下一字段仍然对齐。这不表示收到的是空字符串。检查 `r.fail()` 后，还要检查 `f.type`；类型不符时拒绝消息，或按明确的版本规则转换。缩窄整数前也要检查范围，见上面的 `parseRecord`。升级时尽量保留已有 tag 的类型，新类型使用新 tag。
