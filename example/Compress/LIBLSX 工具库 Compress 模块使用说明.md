# LIBLSX 工具库 Compress 模块使用说明

## 先跑一个可验证的例子

**要做的事：减少日志或传感器批量数据的传输体积。** 先按协议选 zlib、gzip、原始 DEFLATE 或 RLE，再压缩并记录格式；解压时设置输出上限，核对状态与原文。

从项目根目录执行（先按[入门步骤](../README.md)配置 `build/check`；多配置生成器加 `--config Release` 和 `-C Release`）：

```sh
cmake --build build/check --target example_compress lsx_tests --parallel 2
(cd build/check && ctest -V -R '^example_compress$')
```

- **成功时：**输出各格式的压缩前后字节数与 CRC；损坏数据会被拒绝。
- **常见问题：**压缩不保证变小。RLE 更适合连续重复数据，长数据需按协议分帧，不应通过无上限解压解决失败。
- **跟着源码读：**[可执行演示](../../examples/example_compress.cpp) · [模块断言](../../examples/test_compress.cpp)。在 Linux x86 单配置构建中可运行 `./build/check/x86/bin/lsx_tests test_compress.cpp`；其他目标路径见[平台说明](../Platforms/README.md)。


### 先确认收发双方约定的格式

裸 DEFLATE 对应 `deflate/inflate`，zlib 封装对应 `zlibCompress/zlibDecompress`，gzip 对应 `gzipCompress/gzipDecompress`。这三个格式需要各自配对。RLE 将连续同值字节压成值和计数，适合长重复段。原始数据重复度低时，压缩结果可能更大。

验证时检查解压后的字节内容。旧接口用空向量表示空结果或失败；要区分两者请用下方的 `encode/decode`。所有解码接口的原文上限为 64 MiB。`inflate` 的 `expected_size` 仅为初始分配提示，不是长度断言；协议声明的原文长度仍需核验。旧编码器允许给其他工具生成超过此原文上限的数据；同库回环请用一致的原文预算，超出时先分块。示例验证四种回环、CRC32 和 Adler32 验证向量，以及 gzip 校验失败；专项用例还覆盖 RLE 长段、错误计数和 zlib 损坏数据。


## 模块概述

Compress 提供 DEFLATE 系压缩与轻量 RLE。DEFLATE 基于 vendor 的 **miniz 3.1.2**（MIT），随库一起编译，目标板无需 zlib 动态库；RLE 为库内自实现，适合 MCU 上重复度高的传感器数据。命名空间：LSX_LIB::Compress。

| 接口 | 格式 | 说明 |
|------|------|------|
| deflate / inflate | RFC 1951 原始 DEFLATE | 最小体积，无头尾 |
| zlibCompress / zlibDecompress | RFC 1950 zlib 流 | 2 字节头 + Adler-32 尾，不支持预置字典 |
| gzipCompress / gzipDecompress | RFC 1952 gzip | 带 10 字节头 + CRC32/ISIZE 尾 |
| rleEncode / rleDecode | 自定义 [value,count] | 极轻量，重复数据专用 |
| crc32 / adler32 | 校验和 | 复用 miniz 实现 |

旧编解码接口失败返回**空 vector**，校验和返回整数；包含容器的接口可能抛出分配或长度异常。压缩级别 Level：NoCompression(0) / Fastest(1) / Default(6) / Best(10)。

## 使用示例

### 先学带状态的配对接口

```cpp
#include "Compress/Compress.h"
using namespace LSX_LIB::Compress;

int main() {
    constexpr std::size_t budget = 1024; // 原文最多 1024 字节，不是压缩包长度
    const std::vector<std::uint8_t> raw{}; // 合法的空文件
    auto packed = encode(Format::Gzip, raw, budget);
    if (!packed.ok()) return 1;
    auto plain = decode(Format::Gzip, packed.data, budget);
    if (!plain.ok()) return 2;
    return plain.data == raw ? 0 : 3;
}
```

将 `Format::Gzip` 换为 `RawDeflate`、`Zlib` 或 `Rle` 即可使用其他格式。`maxPlain` 默认且最多 64 MiB，传 0 只允许空原文；多成员 gzip 共用这一上限。该预算限制结果长度，不是进程总内存限制。空原文生成标准空流，RLE 为空序列。`Status::LimitExceeded` 表示超限，`InvalidData` 表示格式或校验错误，`CodecError` 表示底层编解码器错误；失败不交付部分结果。

### 对接 PC 的 zlib 发送端

请选择**不使用预置字典**的 zlib 流。例如 Python 发送端用 `zlib.compress(data)`，不要给 `compressobj` 传 `zdict`。接收端用 `decode(Format::Zlib, packet)` 检查状态：

- `Status::UnsupportedDictionary`：头部声明了预置字典（FDICT 和 4 字节 DICTID）。库不提供加载字典的接口，请发送端关闭字典后重新压缩。此时尚未检查后续数据，不能由这个状态判断内容是否完整。
- 旧版 `zlibDecompress` 对这种流仍返回空向量。若已有代码用 `switch` 穷举 `Status`，升级时请补上新分支。

### 已有向量接口

```cpp
#include "Compress/Compress.h"
using namespace LSX_LIB::Compress;
std::vector<std::uint8_t> data{1,2,3}, samples{7,7,7,7};

// 原始 DEFLATE
auto c = deflate(data, Level::Best);
auto back = inflate(c, data.size());   // 传期望大小可减少扩容
// 或 auto back = inflate(c);         // 自动扩容

// zlib 流（与未启用预置字典的 PC 端 zlib 互操作）
auto z = zlibCompress(data);
auto raw = zlibDecompress(z);

// gzip（带 CRC32 校验，损坏可检测）
auto g = gzipCompress(data);
auto out = gzipDecompress(g);

// RLE（重复度高的 ADC 采样）
auto r = rleEncode(samples);
auto s = rleDecode(r);
```

## 实现要点

- **inflate 自动扩容**：miniz 的 MZ_FINISH 在输出缓冲扩容后无法续解，本模块用 MZ_NO_FLUSH 循环驱动，按需增加输出空间，收到流结束标志才算成功。原始 DEFLATE 和 zlib 只接受单流，不接受流后附加数据。
- **zlib 尾部校验**：zlib 流必须等 MZ_STREAM_END 才算完成（Adler-32 校验），不能因输入耗尽提前退出。
- **gzip 完整性**：逐成员校验可选头 CRC、CRC32 与 ISIZE，顺序合并原文。任何成员失败均不交付部分结果。
- **RLE 边界**：count 上限 255，count=0 或奇数长度输入拒绝；不重复数据会膨胀（最差 2 倍）。

## 选型建议

| 场景 | 推荐 |
|------|------|
| 与 PC/网络互操作 | zlib（无预置字典）/ gzip |
| 板内存储、追求最小体积 | 原始 deflate |
| MCU 无堆、重复度高的数据 | 仅 `rleEncodeTo` / `rleDecodeTo`，普通向量接口仍使用堆 |
| 需要校验压缩完整性 | gzip（自带 CRC32）或 zlib（Adler-32） |

**固定缓冲区示例**：`rleEncodeTo` 和 `rleDecodeTo` 都按单帧原文大小限制为 `MaxPlainSize`（64 MiB，含上限）。原文超过上限时，编码现在直接返回 `Status::LimitExceeded`，扩大输出区也无效。请先拆分原文，分别传递每帧的编码长度并逐帧解码，不要拼成一个超限帧。旧向量接口 `rleEncode` 仍可为外部工具编码更大原文。

输入和输出区域不得重叠；失败时 `written` 为 0，忽略整个输出区。预留空间不足时返回 `Status::BufferTooSmall`。编码后的长度可能比原文大，因此编码区按最差情况预留两倍，解码时只传入实际写入的字节数。

```cpp
const std::uint8_t raw[]{4, 4, 4, 4};
static_assert(sizeof raw <= LSX_LIB::Compress::MaxPlainSize);
std::uint8_t packed[2 * sizeof raw], restored[sizeof raw];
auto enc = LSX_LIB::Compress::rleEncodeTo(raw, sizeof raw, packed, sizeof packed);
if (enc.ok()) {
    auto dec = LSX_LIB::Compress::rleDecodeTo(packed, enc.written, restored, sizeof restored);
    if (dec.ok()) { /* 使用 restored 的前 dec.written 字节 */ }
}
```

## 与 Serialize / DataTransfer 组合

压缩前先序列化：Serialize 输出 → zlibCompress → DataTransfer 发送；接收端 zlibDecompress → BinaryReader 解码。gzip 尾部的 CRC32 还能顺带做传输完整性校验。
