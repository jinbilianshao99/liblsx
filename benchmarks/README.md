# 0.9.0｜离线微基准

```sh
cmake -S . -B build/perf -DCMAKE_BUILD_TYPE=Release -DLSX_BUILD_BENCHMARKS=ON
cmake --build build/perf --target bench_frameparser bench_embedded --parallel 2
./build/perf/x86/bin/bench_frameparser
./build/perf/x86/bin/bench_embedded
```

FrameParser 每组约 2 MiB，预热两次，测九次取中位数，比较帧内容、计数、字节和及剩余状态。ByteRing 使用非二次幂容量 1021，每次写、读、校验 8/32/256 字节，累计每组 8 MiB，预热一次，测九次。输出单位分别为每输入字节和每轮操作的纳秒。任何断言失败都不是有效速度数据。

对比旧版请用**各自版本的头文件和实现**，不要拿 0.9.0 的头去链接旧库：

```sh
old=/path/to/liblsx-0.8.5
out="$(mktemp -d)"
g++ -std=c++17 -O3 -DNDEBUG -I"$old/Include" "$old/benchmarks/bench_frameparser.cpp" "$old/src/Protocol/FrameParser.cpp" -o "$out/base"
g++ -std=c++17 -O3 -DNDEBUG -IInclude benchmarks/bench_frameparser.cpp src/Protocol/FrameParser.cpp -o "$out/next"
for run in 1 2 3 4 5 6; do
  if [ $((run%2)) -eq 1 ]; then order="base next"; else order="next base"; fi
  for variant in $order; do "$out/$variant" > "$out/$variant-$run.csv"; done
done
```

保证相同主机、固定一颗可用逻辑 CPU、相同参数和工作负载。先检查每行的 bytes、frames、sum 完全一致，再分别按 profile 聚合六个 median_ns_per_byte。真实板卡请先测自己的帧长、转义与输入分块；不能将微基准当作串口或以太网实际吞吐。[本次结果与限制](../docs/VALIDATION-0.9.0.md)。

本版数据：[六轮交替聚合](results/0.9.0/pairs.csv) · [固定队列聚合](results/0.9.0/ring.csv)。同目录 base-N、next-N、embedded-N 为每轮原始输出。

---

以下是旧版可复现材料，仅适用于对应历史源码。

# FrameParser 离线微基准

## 正式版 v0.8.4 的单版检查

正式版沿用帧尾短路判断，并调整了回调重入与异常处理。以下单版命令检查当前实现；后续章节的两版对比数据来自此前的第二候选版，不代表本次正式版的提速幅度。若要重现历史对比，请进入第二候选版源码目录执行后面的命令，勿用正式版的测试或头文件替代。

```bash
out=$(mktemp -d)
g++ -std=c++17 -O3 -DNDEBUG -IInclude benchmarks/bench_frameparser.cpp src/Protocol/FrameParser.cpp -o "$out/bench"
"$out/bench"
```

## 历史对比：第二候选版

**目的：**对比同一批合成帧在两个实现上的解析成本。基线每收到一个可参与帧尾匹配的字节，都可能调用 `memcmp`。候选版先比较当前字节和帧尾的最后一个字节；不同就不再比较整个帧尾。单字节帧尾只需这一次比较。多字节帧尾仍须满足原来的长度、转义边界和完整匹配条件。

改动仅位于 `src/Protocol/FrameParser.cpp` 的分隔符定帧分支。不预读下一批数据，不缓存跨回调的指针，不改变逐字节状态机、长度模式、回调调用顺序或公开头文件。

## 复现：先准备两份实现

在**候选版源码根目录**中打开 Bash。若你现在打开的是预编译 SDK，请先解压源码包；下面需要源码而不只是已编译的库。以下命令都在同一个终端中执行，无需联网、CMake 或第三方测试库。先创建单独的输出目录：

```bash
set -eu
out=$(mktemp -d)
echo "结果目录：$out"
```

**方式 A：两个已解压的源码包**（无需 Git）。把 `old` 改为上一版 `liblsx-v0.8.4-docs-revised-source.zip` 解压后直接包含 `src/` 与 `Include/` 的目录：

```bash
old=/path/to/liblsx-v0.8.4
cmp "$old/Include/Protocol/FrameParser.h" Include/Protocol/FrameParser.h
cp "$old/src/Protocol/FrameParser.cpp" "$out/base.cpp"
```

**方式 B：Git 仓库**。仅当本地有相应基线提交时，用下面的命令代替方式 A。若提交 ID 不同，也可使用能得到下列同一文件摘要的本地引用。

```bash
ref="<你的基线分支、标签或提交>"
git show "$ref:Include/Protocol/FrameParser.h" > "$out/base.h"
cmp "$out/base.h" Include/Protocol/FrameParser.h
git show "$ref:src/Protocol/FrameParser.cpp" > "$out/base.cpp"
```

两种方式使用相同的候选版基准程序和头文件，只替换一个实现文件。以下为此次对比的 SHA-256；如果不同，仍可测自己的版本，但不应当作同一组对比。

```text
cff7448f83e9a1c8a4ee0304b034872865de9b3c3a9788450adc77155a6e7c65  基线 FrameParser.cpp
c0f26b091a4fb5d22f7f77782a92eb6552a621b86d2a5afa384dccec687b2715  候选 FrameParser.cpp
0988f7fb7416de032efd3ae41509174c533ad3c7eaf61cf22915c7eb311dc906  公共 FrameParser.h
```

## 编译、验证与测量

```bash
sha256sum "$out/base.cpp" src/Protocol/FrameParser.cpp Include/Protocol/FrameParser.h
flags=(-O3 -std=c++17 -DNDEBUG -Wall -Wextra -Wpedantic -IInclude)
for v in base candidate; do
    src="$out/base.cpp"
    if [[ $v == candidate ]]; then src=src/Protocol/FrameParser.cpp; fi
    g++ "${flags[@]}" benchmarks/bench_frameparser.cpp "$src" -o "$out/$v"
    g++ "${flags[@]}" tests/test_main.cpp tests/test_protocol.cpp "$src" -o "$out/test-$v"
    "$out/test-$v"
    g++ "${flags[@]}" examples/example_protocol.cpp "$src" -o "$out/example-$v"
    "$out/example-$v"
done

# Linux：将下方 3 换成允许且较空闲的同一个逻辑 CPU。没有 taskset 时不绑核。
pin=()
if command -v taskset >/dev/null; then
    taskset -pc $$
    pin=(taskset -c 3)
fi
for i in 1 2 3 4 5; do
    if ((i % 2)); then order='base candidate'; else order='candidate base'; fi
    for v in $order; do
        "${pin[@]}" "$out/$v" > "$out/$v-$i.csv"
    done
done
```

可用 Python 3 标准库汇总十份 CSV。输出为基线及候选的中位耗时、候选耗时变化百分比、五对结果中候选较快的次数。负的耗时变化表示更快。

```bash
python3 - "$out" <<'PY'
import csv, pathlib, statistics, sys
root = pathlib.Path(sys.argv[1])
data = {"base": {}, "candidate": {}}
identity = {}
for version in data:
    for i in range(1, 6):
        with (root / f"{version}-{i}.csv").open() as file:
            for row in csv.DictReader(file):
                name = row["profile"]
                check = row["bytes"], row["frames"], row["sum"]
                if identity.setdefault(name, check) != check:
                    raise SystemExit("结果不一致：" + name)
                data[version].setdefault(name, []).append(float(row["median_ns_per_byte"]))
if set(data["base"]) != set(data["candidate"]) or len(identity) != 7:
    raise SystemExit("缺少测试场景")
for name, a in data["base"].items():
    b = data["candidate"][name]
    if len(a) != 5 or len(b) != 5:
        raise SystemExit("轮数不一致：" + name)
    x, y = statistics.median(a), statistics.median(b)
    print(f"{name:18} {x:.4f} -> {y:.4f} ns/B  {(y/x-1):+.1%}  {sum(p>q for p,q in zip(a,b))}/5")
PY
```

## 负载与实测

- Linux x86_64，Intel Xeon Platinum 8573C，逻辑 CPU 3，GCC 14.2.0。共享虚拟环境下的墙钟时间，未隔离其他任务。
- 每个场景用固定序列生成约 2 MiB 连续完整帧。每个进程每个场景先预热 2 次，再测 9 次取中位数。两版本交替先后顺序共测 5 对，表中报告 5 个进程中位数的中位数，方括号内为这些中位数的最小值和最大值。
- 只对 `feed` 和同步回调计时。包含每帧逐字节比对与字节累加，不包含生成数据、创建解析器和打印结果。每轮检查所有帧内容、回调次数、字节和、收帧数、拒收数与残留长度；任一不符即失败。单位是每个**输入字节**耗费的纳秒，不是网络吞吐率。
- 基线及候选的 Protocol 示例与 20 个用例均通过，输出一致。两个新用例覆盖任意分片位置的“末字节相同但帧尾不完整”，以及回调内先复制、重置、切换分隔符并同步喂入完整嵌套帧。

| 场景及每轮帧数 | 基线 ns/B | 候选 ns/B | 耗时变化 | 较快轮次 |
|---|---:|---:|---:|---:|
| `crlf32_frame`：32 B，逐帧调用，65,536 帧 | 14.4336 [14.07, 17.76] | 6.3743 [3.53, 7.16] | −55.8% | 5/5 |
| `crlf32_bulk`：同一数据，一次提交 | 14.4364 [14.15, 17.72] | 6.4106 [3.58, 6.64] | −55.6% | 5/5 |
| `crlf1024_bulk`：1,024 B，2,048 帧 | 14.7413 [14.23, 17.58] | 3.3153 [2.98, 5.82] | −77.5% | 5/5 |
| `lf64_bulk`：单字节 LF，32,768 帧 | 14.9196 [14.40, 17.85] | 3.4868 [3.24, 6.22] | −76.6% | 5/5 |
| `escaped_bulk`：载荷内转义 CR 后接 LF，29,127 帧 | 10.8048 [10.38, 13.55] | 4.0960 [3.92, 7.14] | −62.1% | 5/5 |
| `frequent_lf_bulk`：载荷半数是 LF，帧尾仍为 CRLF，32,768 帧 | 15.1751 [14.29, 17.81] | 7.9650 [7.59, 10.27] | −47.5% | 5/5 |
| `length16_bulk`：两字节小端长度对照，32,768 帧 | 7.6010 [4.36, 7.82] | 5.0961 [4.31, 7.91] | 不作加速结论 | 3/5 |

六种分隔符场景中，候选版五轮均较快。长度模式不经过修改分支，有两轮反而较慢，且不同轮次区间高度重叠，应视为波动，不能拿中位数差异推断长度模式提速。基准使用可预测的重复数据；若几乎每字节都命中帧尾末字节，短路机会会减少。这些数字不代表随机数据、业务回调、端到端收发、ARM 或其他编译器的性能保证。
