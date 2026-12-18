# LIBLSX 工具库 Crypto 模块使用说明

## 先跑一个可验证的例子

**要做的事：识别摘要、消息认证与编码的区别。** 使用固定测试向量核对 SHA-256、HMAC、十六进制和 Base64；了解密钥、分组、填充和计数器参数后再看兼容性加密接口。

从项目根目录执行（先按[入门步骤](../README.md)配置 `build/check`；多配置生成器加 `--config Release` 和 `-C Release`）：

```sh
cmake --build build/check --target example_crypto lsx_tests --parallel 2
(cd build/check && ctest -V -R '^example_crypto$')
```

- **成功时：**能看到摘要、编码及常量时间比较结果；错误长度和非法编码在断言中被拒绝。
- **常见问题：**演示密钥只用于对照，禁止用于生产。编码不等于加密；原始分组模式不提供认证，新协议应优先采用经过审计的认证加密方案。
- **跟着源码读：**[可执行演示](../../examples/example_crypto.cpp) · [模块断言](../../examples/test_crypto.cpp)。在 Linux x86 单配置构建中可运行 `./build/check/x86/bin/lsx_tests test_crypto.cpp`；其他目标路径见[平台说明](../Platforms/README.md)。


### 分清加解密、鉴别和编码

| 任务 | 接口 | 结果 |
|---|---|---|
| 对照协议实现 AES | `Aes` 与 `AesMode` | CBC 可处理非整块，CTR 保留原长度，ECB 以 16 字节对齐 |
| 计算摘要或带密钥的鉴别值 | `sha256*`、`hmacSha256*` | 可选原始字节或十六进制字符串 |
| 让字节能放进文本 | `base64Encode/Decode`、`hexEncode/Decode` | 可逆文本表示 |
| 比较等长候选字节 | `constantTimeEquals()` | 返回相等与否 |

先运行固定向量验证。示例里的固定密钥和 IV 用于复现输出。应用应管理独立密钥和符合模式要求的 IV，并使用带认证的方案保护敏感消息。原始 AES-CBC/CTR 接口只完成加解密。兼容接口在失败或空输入时可能得到空向量。接入新代码时用 `encryptChecked`、`decryptChecked`、`base64DecodeChecked`、`hexDecodeChecked`：`std::nullopt` 表示校验失败，存在的空向量表示成功处理空内容。容器分配异常仍可能抛出。示例及专项用例覆盖三种 AES 模式、密钥长度、填充、摘要、HMAC 和两种编码。


## 模块概述

Crypto 提供嵌入式设备常用的对称加密、摘要、消息认证与编码能力。AES 基于 vendor 的 **tiny-AES-c**（Unlicense，公有领域），SHA-256/HMAC/Base64/Hex 为库内纯实现。全部随库编译，目标板无需 OpenSSL 等外部动态库。命名空间：LSX_LIB::Crypto。

| 组件 | 能力 | 来源 |
|------|------|------|
| Aes | AES-128/192/256，ECB/CBC/CTR | tiny-AES-c（Unlicense） |
| sha256 / sha256Hex | SHA-256 摘要 | 库内实现（FIPS 180-4） |
| hmacSha256 / hmacSha256Hex | HMAC-SHA256 | 库内实现（RFC 2104） |
| base64Encode / base64Decode | Base64 | 库内实现（RFC 4648） |
| hexEncode / hexDecode | 十六进制 | 库内实现 |
| constantTimeEquals | 常量时间比较 | 库内实现 |

## AES 使用说明

```cpp
#include "Crypto/Aes.h"
using namespace LSX_LIB::Crypto;

// 复现用测试数据。这里的固定密钥、IV 和计数器不能照抄到生产环境。
std::vector<std::uint8_t> plaintext{1, 2, 3}, data{4, 5}, block16(16, 0);
std::vector<std::uint8_t> key(16, 0x2B);   // 16/24/32 字节 → AES-128/192/256
std::vector<std::uint8_t> iv(16, 0x00);
Aes aes(key);
if (!aes.valid()) { /* 密钥长度非法 */ }

// CBC（用于兼容）：自动 PKCS#7 填充，任意长度输入
auto cipher = aes.encrypt(plaintext, AesMode::CBC, iv);
auto plain  = aes.decrypt(cipher,   AesMode::CBC, iv);

// CTR：流加密，无需填充，任意长度
std::vector<std::uint8_t> counter(16, 1);
auto stream = aes.encrypt(data, AesMode::CTR, counter);
auto back   = aes.decrypt(stream, AesMode::CTR, counter);

// ECB：仅用于兼容旧协议（不安全），输入必须 16 字节对齐
auto blk = aes.ecbEncrypt(block16);
```

### 安全须知

- **ECB 不具备语义安全性**，相同明文块产生相同密文块，新协议优先选择经过审查的认证加密实现。
- **IV 对同一密钥绝不可复用**；CBC 每条消息使用新生成且不可预测的 IV，CTR 同一密钥下各消息占用的计数器块范围不得重叠。
- 本模块只提供加密原语，**不提供认证加密**（如 GCM）。兼容旧协议需单独做消息认证时，使用与加密密钥独立的 MAC 密钥，按协议无歧义编码相关头字段、IV 或计数器以及密文，对其整体计算 HMAC；接收端先验证 MAC，再解密。
- CBC 解密带 PKCS#7 填充校验，只判断填充格式，不能保证检测到消息被改动。

### AES API 参考

| 方法 | 说明 |
|------|------|
| Aes(key) / valid() | 构造与有效性；移动后源对象无效，可重新赋值 |
| encryptChecked / decryptChecked | 统一入口，返回 `std::optional<std::vector<std::uint8_t>>` |
| ecbEncrypt / ecbDecrypt | 16 字节对齐块 |
| cbcEncrypt / cbcDecrypt | 自动 PKCS#7 填充 |
| ctrXcrypt | 流加密（加解密同函数） |
| encrypt / decrypt(data, mode, iv) | 统一入口 |
| pkcs7Pad / pkcs7Unpad | 填充工具 |

## 摘要与 HMAC

```cpp
#include "Crypto/Hash.h"
using namespace LSX_LIB::Crypto;

std::string h = sha256Hex("abc");       // ba7816bf...15ad
std::string mac = hmacSha256Hex("key", "what do ya want for nothing?");
```

SHA-256 支持任意长度输入（已用 100 万字节标准向量验证）；HMAC 密钥超 64 字节自动先哈希。constantTimeEquals(a, an, b, bn) 用于比较 MAC/标签，对等长数据逐字节比较；功能测试不能证明其在特定硬件和编译参数下是常量时间。

## Base64 / Hex

```cpp
#include "Crypto/Hash.h"
using namespace LSX_LIB::Crypto;

const std::string raw_bytes("A\0B", 3);
auto enc = base64Encode(raw_bytes);
auto dec = base64DecodeChecked(enc, Base64Policy::Canonical);
if (dec) {                              // 有值才可使用 *dec
    auto hx = hexEncode(*dec);          // 输出小写
    auto raw = hexDecodeChecked(hx);    // 大小写输入均可
}
```

`Base64Policy::AllowWhitespace` 是默认兼容模式，允许空格、TAB、CR、LF。`Canonical` 要求无空白且末组未用位为零。两者均只接受一个完整的 Base64 值，填充只能出现在最后一组。

## 与 Serialize / Protocol 组合

典型安全帧：FrameParser 切帧 → 核验整个消息的 HMAC → AES 解密 → Serialize 解码载荷。

## 第三方许可

tiny-AES-c 为 Unlicense（公有领域），miniz 为 MIT，均见 Include/third_party/README.md。本模块不引入任何需要目标板额外安装的动态库。
