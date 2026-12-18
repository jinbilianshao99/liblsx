# LIBLSX 工具库 Result 模块使用说明

## 先跑一个可验证的例子

**要做的事：显式处理成功值与错误值。** 先判断 isOk()/isErr()，再取 value()/error()；连续转换用 map，只有动作没有返回值时选 void 特化。

从项目根目录执行（先按[入门步骤](../README.md)配置 `build/check`；多配置生成器加 `--config Release` 和 `-C Release`）：

```sh
cmake --build build/check --target example_result lsx_tests --parallel 2
(cd build/check && ctest -V -R '^example_result$')
```

- **成功时：**能看到正确端口、默认处理和转换结果；“保存失败”这一行用于演示错误分支。
- **常见问题：**错误对象上取成功值会触发异常。借用的指针或引用不会延长对象生命周期，异步任务应保存拥有数据的值。
- **跟着源码读：**[可执行演示](../../examples/example_result.cpp) · [模块断言](../../examples/test_result.cpp)。在 Linux x86 单配置构建中可运行 `./build/check/x86/bin/lsx_tests test_result.cpp`；其他目标路径见[平台说明](../Platforms/README.md)。


### 第一次处理可能失败的调用

返回 `Ok(value)` 或 `Err(error)`，调用者先用 `isOk()/isErr()` 判断分支，再访问 `value()/error()`。需要提供默认值时用 `valueOr(fallback)`。只想对成功结果做转换时用 `map()`，错误会沿调用链传递。保存文件等只有成败的操作使用 `Result<void, E>`，默认字符串错误类型可用 `VoidResult` 和 `OkVoid()`。

只访问当前分支。调试构建的 `assert` 会提示错支访问。`Result<T,E>` 通过变体的索引区分成功和错误，因此两者可以同型，例如 `Result<std::string, std::string>`。示例比较成功值、默认值、保留错误的映射和 void 成败。


---

## 目录

1. [模块概述](#模块概述)
2. [快速上手](#快速上手)
3. [API 参考](#api-参考)
4. [void 特化](#void-特化)
5. [与其它错误风格的对比](#与其它错误风格的对比)
6. [常见错误用法与规避](#常见错误用法与规避)

---

## 模块概述

Result<T, E> 表示"值或错误的二者取一"，是 C++17 缺失的 std::expected 过渡方案。
目标是统一错误处理风格：库内不再混用 bool 返回 + 输出参数、魔法返回值、异常。

核心特性：

* **类型安全**：成功值与错误信息都是一等公民，编译期强制检查
* **header-only**，零依赖
* **fail fast**：Err 状态访问 value() 会触发 assert（Debug 构建立即暴露编程错误）
* **valueOr**：失败给默认值的一行写法
* **map**：成功链式变换，错误自动传播
* **void 特化**：只关心成败的接口

---

## 快速上手

```cpp
#include "Result/Result.h"
#include <iostream>
#include <string>

using LSX_LIB::Result::Result;
using LSX_LIB::Result::Ok;
using LSX_LIB::Result::Err;

Result<int, std::string> parse(const std::string& s) {
    if (s == "42") return Ok(42);
    return Err("bad input: " + s);
}

int main() {
    auto r = parse("42");         // 留下对象，检查后再取引用
    if (r.isOk()) {
        const auto& value = r.value();
        std::cout << value;       // 42
    } else {
        std::cerr << r.error();
    }

    // 失败给默认值（一行）
    int port = parse("80").valueOr(8080);
    return port == 8080 && r.isOk() ? 0 : 1;
}
```

---

## API 参考

| 方法 | 说明 |
|------|------|
| `Result(OkTag<T>)` / `Ok(v)` | 构造成功分支 |
| `Result(ErrTag<E>)` / `Err(e)` | 构造失败分支 |
| `bool isOk() / isErr()` | 状态检查 |
| `value()` | 成功分支：具名对象返回引用，临时对象按值返回 |
| `error()` | 错误分支：具名对象返回只读引用，临时对象按值返回 |
| `T valueOr(T fallback)` | 取值，失败给默认值 |
| `auto map(Fn&&)` | Ok 时变换值，Err 时传播错误；只适用于非 void 的成功值 |
| `Result(std::in_place, args...)` | 在成功分支直接构造 T，无需先构造标签 |

**移动与映射。** 对具名对象调用 `valueOr` 会复制成功值；`map` 将成功值以 `const T&` 交给回调，错误分支直接复制 E 一次（包括映射到 void），即使 E 显式删除了移动构造也可使用。若 T 或 E 仅可移动，可对非 const 对象调用 `std::move(r).valueOr(...)` 或 `std::move(r).map(...)` 交出所有权。后者将成功值按右值传入、出错则移动 E；若 E 不能移动但可复制，则复制。可用的移动构造若抛出异常，异常会传给调用方，不再尝试复制。回调返回 void 时得到 `Result<void,E>`；返回普通对象引用会形成独立值，须能从该引用构造。回调返回指针或视图并不延长其所指数据的寿命。回调自身抛出的异常会传给调用方。

**映射数组时保留数据。** 若 `Packet::bytes` 是原生数组，`r.map(&Packet::bytes)` 或返回数组引用的回调会在编译时被拒绝，避免把数组悄悄变为借用指针。请直接使用 `std::array` 成员，或在回调里复制字节：

```cpp
#include "Result/Result.h"
#include <array>

struct Packet { unsigned char bytes[2]{1, 2}; };

int main() {
    LSX_LIB::Result::Result<Packet> r(std::in_place);
    auto snapshot = r.map([](const Packet& p) {
        return std::array<unsigned char, 2>{p.bytes[0], p.bytes[1]};
    });
    r.value().bytes[0] = 7;
    return snapshot.value()[0] == 1 ? 0 : 1;  // 快照不会随原对象变化
}
```

注意：`[](const Packet& p) { return p.bytes; }` 的返回类型由 C++ 自动推导成指针，在进入 `map` 前就丢失了数组类型。如果只需借用，请显式返回 `&p.bytes[0]`，保持原对象存活且地址有效，不要从临时结果借用。

**从候选版迁移。** 重新编译库、SDK 和所有使用者，不混用旧版头文件和二进制。非 void 的 `Result<T,E>` 只有 T、E 均能无异常移动构造时才允许赋值，且仍须满足底层变体对复制或移动的要求。这避免跨分支切换时出现既无值也无错误的情形。若自定义类型的移动构造可能抛出，请直接以 `auto next = make_result();` 构造新对象，不要反复给旧结果赋值；也可以用独占指针传递大对象。不要为绕过约束而把可抛出的移动构造标为 `noexcept`。具名结果上的引用只在该对象仍生存且分支未切换时有效；对临时结果取值时请按值接收。

---

## void 特化

只关心成败的接口使用 `Result<void>`：

```cpp
#include "Result/Result.h"
#include <iostream>
#include <string>

using LSX_LIB::Result::Result;
using LSX_LIB::Result::Err;

// 用布尔值表示一次写入是否成功，例子不访问真实文件。
Result<void> save_config(bool written) {
    if (!written) return Err(std::string("write failed"));
    return {};              // 默认构造 = 成功，不构造错误对象
}

int main() {
    auto result = save_config(false);
    if (result.isErr()) std::cerr << result.error();
    return result.isErr() && save_config(true).isOk() ? 0 : 1;
}
```

---

## 与其它错误风格的对比

| 风格 | 问题 | Result 的解法 |
|------|------|--------------|
| bool + 输出参数 | 调用方容易漏检查，无法携带错误详情 | 错误是返回值一部分，编译期可见 |
| 魔法返回值（-1/null） | 与合法值冲突，需查文档 | 状态与值分离，无歧义 |
| 异常 | 嵌入式常禁用异常；控制流不可见 | 业务错误作为返回值传递，构造、复制、回调仍可能抛出异常 |

---

## 常见错误用法与规避

### 1. Err 状态访问 value()

Debug 构建会触发断言。关闭断言且启用异常时，非 void 版本错支访问会由 `std::get` 抛出 `std::bad_variant_access`；void 版本错取错误时由 `std::optional::value` 抛出 `std::bad_optional_access`。这不是正常的错误处理方式，不能依赖错支访问。禁用异常的构建未验证。
访问前必须用 isOk()/isErr() 分支，或使用 valueOr() 提供默认值。

### 2. 忽略返回的 Result

```cpp
save_config(true);        // [[nodiscard]]，编译器可提示结果被忽略
// 建议：
if (!save_config(true).isOk()) { /* 处理 */ }
```

### 3. 把 Result 当 optional 用

Result 的 Err 应承载"为什么失败"的信息。只想表达"有没有"时，
std::optional 语义更轻（本库 Memory 模块的 Pop/Dequeue 即是）。
