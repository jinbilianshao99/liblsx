# 串口半包实战：用固定容量收发二进制消息

假设一条消息是 `00 04 78 56 34 12`。前两字节为大端无符号长度 4，后四字节是小端采样值 `0x12345678`。第一次只收到 3 字节，不能把半个样本交给业务，也不应把收到的前半段丢掉。

这两个头文件只需要 C++17 标准库，不依赖 liblsx 的编译模块。它们不申请堆空间、不启动线程、不访问设备。在栈很小的任务里，把大容量对象放在合适的静态或长期存储区；不要因为“不分配堆内存”就忽略对象本身占用的空间。

## 1. 编译运行

```sh
c++ -std=c++17 -O2 -IInclude examples/example_embedded.cpp -o example_embedded
./example_embedded
```

期望输出 `length=4 sample=0x12345678`。源码见 [example_embedded.cpp](../../examples/example_embedded.cpp)。如果在 Windows 的开发者终端，使用 `cl /std:c++17 /EHsc /utf-8 /IInclude examples\example_embedded.cpp`，然后运行 `.\example_embedded.exe`。示例为了报告错误使用异常和 iostream；两个组件本身无需异常和 RTTI。

## 2. 先确认长度，再消费消息

```cpp
#include "MemoryManagement/ByteRing.h"
#include "Serialize/Endian.h"
#include <cstdint>

using Rx = LSX_LIB::Memory::ByteRing<128>;
enum class Step { NeedMore, Ready, InvalidLength };

Step takeSample(Rx& rx, std::uint32_t& sample) {
    std::uint8_t header[2]{};
    if (rx.peek(header, sizeof header) != sizeof header) return Step::NeedMore;
    std::uint16_t length{};
    if (!LSX_LIB::Serialize::readBE(header, sizeof header, length) || length != 4) {
        // 本例无同步标记，错误后停止本轮并丢弃当前输入，重新建立消息边界。
        rx.clear();
        return Step::InvalidLength;
    }
    std::uint8_t frame[6]{};
    if (!rx.tryRead(frame, sizeof frame)) return Step::NeedMore;
    return LSX_LIB::Serialize::readLE(frame + 2, sizeof frame - 2, sample)
        ? Step::Ready : Step::InvalidLength;
}
```

1. 收到数据块时调用 `rx.tryWrite(data, n)`；失败时整个输入未入队，调用方应保留这一块、暂停读取或记录丢帧。若上层允许分段，可用 `write` 并保存未写入的尾部。
2. `peek` 只看不取。长度不足、长度不合法和完整消息是三种状态。必须先验证长度再决定读取多少字节，不能按外部长度直接分配无限制的缓存。
3. `tryRead` 对不足的数据不做任何修改；第二次收包后可直接重试。一次来了多条消息时，对 `Ready` 继续循环，到 `NeedMore` 时停下。
4. 无同步标记的协议不能从任意错位恢复。遇到无效长度时，本例采取清空并等待上层重新同步的策略。已有帧头、帧尾、转义和校验规则时优先用 [FrameParser](../../examples/example_protocol.cpp)。

## 3. 两个 API 的边界

| 接口 | 成功结果 | 失败或边界 |
|---|---|---|
| `ByteRing<N>` | N 个字节全部可用，N 可非 2 的幂 | N=0 编译期拒绝；对象还含两个位置计数 |
| `size/freeSpace/capacity/empty/full` | 查询已用、剩余、容量、空、满 | 常数时间；不加锁 |
| `write/read` | 返回实际传输字节数，写满不覆盖，读会消费 | 空指针或零长度返回 0，允许短操作 |
| `tryWrite/tryRead` | 整块转移返回 true | 不足时返回 false，队列与输出不变；零长度即使为空指针也成功 |
| `peek(dst,n,offset)` | 从距队首 offset 字节处拷贝，不消费 | 超出已有数据返回 0；dst 要能容纳实际结果 |
| `discard(n)/clear()` | 丢弃最多 n 字节并返回实际数，或清空全部 | 不擦除底层存储，不用于清除敏感数据 |
| `readBE/readLE` | 按输出变量宽度读大端/小端值 | 空指针、长度不足不修改输出 |
| `writeBE/writeLE` | 按明确指定的无符号类型写出字节 | 参数必须是 uint8_t、uint16_t、uint32_t、uint64_t；空指针或长度不足不写入 |

输入、输出内存由调用者负责，不能与环形对象重叠。`try` 表示整块操作，不代表多线程原子性。多个线程或中断同时访问时应在外部同步；跨线程消息传递可用 [Channel](../Channel/README.md)。`clear`、`discard` 是常数时间，实际拷贝分成至多两段，不为回绕移动整段旧数据。

## 4. 验证与性能

```sh
cmake -S . -B build/embedded -DENABLE_TESTS=ON -DLSX_BUILD_BENCHMARKS=ON -DCMAKE_BUILD_TYPE=Release
cmake --build build/embedded --target lsx_tests bench_embedded --parallel 2
./build/embedded/x86/bin/lsx_tests test_embedded.cpp
./build/embedded/x86/bin/bench_embedded
```

[四组断言](../../examples/test_embedded.cpp)覆盖容量 1、奇数容量回绕、空指针、截断和失败不变；另以固定种子做 12,000 步队列模型对照，检查每一步的完整内容。基准输出为 8、32、256 字节块的一次写入、读取、字节序转换与校验的合计时间；不能视为板卡的串口速率。
