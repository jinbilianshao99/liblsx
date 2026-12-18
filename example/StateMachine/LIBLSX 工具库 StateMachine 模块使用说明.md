# LIBLSX 工具库 StateMachine 模块使用说明（通用可扩展状态机）

## 先跑一个可验证的例子

**要做的事：管理设备启动、运行和故障恢复。** 列出状态与事件，注册守卫、转换及动作后再派发；需要超时可绑定 TimerWheel，最后导出 DOT 检查状态关系。

从项目根目录执行（先按[入门步骤](../README.md)配置 `build/check`；多配置生成器加 `--config Release` 和 `-C Release`）：

```sh
cmake --build build/check --target example_statemachine lsx_tests --parallel 2
(cd build/check && ctest -V -R '^example_statemachine$')
```

- **成功时：**输出派发结果和 DOT 文本，不需要预装图形工具。
- **常见问题：**守卫不满足便不会转换。父层级不能成环；并发派发或回调重入时按接口定义处理队列，不从回调同步等待自己结束。
- **跟着源码读：**[可执行演示](../../examples/example_statemachine.cpp) · [模块断言](../../examples/test_statemachine.cpp)。在 Linux x86 单配置构建中可运行 `./build/check/x86/bin/lsx_tests test_statemachine.cpp`；其他目标路径见[平台说明](../Platforms/README.md)。


### 先写一张转换表

以 `当前状态 → 事件 → 下一状态` 为基本单元。给需要判定条件的转换加 guard，需要更新上下文的转换加 action。以 `currentState()` 查看当前状态，`isIn()` 判断当前状态是否属于父层次。子状态没有精确规则时会查找父层次，`addAnyTransition()` 可补充通配规则。

主循环用单调递增的毫秒时间戳调用 `tick(now_ms)`。使用 `TimerDriven` 时由 `TimerWheel` 驱动。 `onTransition()` 和 `history()` 适合诊断，`toDot()` 可检查注册的边。Context 由调用方持有，应至少与状态机同寿命。示例验证 guard 成功与拒绝、父层次、通配、到期和历史导出；专项用例覆盖重入、并发及计时器适配。


## 模块概述

StateMachine<State, Event, Context> 是一个 **header-only、零第三方依赖** 的通用有限状态机，面向嵌入式 Linux 的设备控制、协议会话、流程编排。命名空间：LSX_LIB::StateMachine。

| 目标 | 实现方式 |
|------|----------|
| 泛型 | State/Event 可为枚举、字符串、整数或自定义值类型（要求见下文）；Context 为业务数据引用 |
| 可扩展 | 转换表运行时注册（addTransition / setParent / addTimeout），无需改类 |
| 层次状态 | 子状态未定义转换时回退到父状态（父子继承 + 子覆盖） |
| 可观测 | 转换历史、全局观察钩子、Graphviz DOT 导出 |
| 可组合 | 可选 TimerWheel 适配器实现真实时钟驱动超时 |
| 嵌入式友好 | 无内部线程、tick() 由主循环驱动，适合由应用控制转换时机 |
| 重入安全 | 动作内再次 dispatch 排队而非递归；recursive_mutex 保护 |

## 快速上手

    #include "StateMachine/StateMachine.h"

    enum class S { Idle, Running, Stopped, Paused, Fault };
    enum class E { Start, Stop, Error, Reset, Timeout };
    struct Ctx { int ticks = 0; bool enabled = true; std::vector<std::string> log; };

    Ctx ctx;
    LSX_LIB::StateMachine::StateMachine<S, E, Ctx> fsm(S::Idle, ctx);

    fsm.addTransition(S::Idle, E::Start, S::Running);
    fsm.addTransition(S::Running, E::Stop, S::Stopped);
    fsm.onEntry(S::Running, [](Ctx& c) { c.ticks = 0; });

    fsm.dispatch(E::Start);        // -> Running（触发 onEntry）

## 转换配置

### 精确转换与守卫/动作

    fsm.addTransition(S::Idle, E::Start, S::Running,
        [](Ctx& c) { return c.enabled; },                 // guard，可空
        [](Ctx& c) { c.log.push_back("started"); });     // transition action，可空

守卫返回 false 时状态不变（GuardRejected），历史中记录一条拒绝记录。动作按 onExit(from) → transition action → onEntry(to) 顺序执行；**自转换（from==to）同样触发 exit+entry**（UML 语义）。

### 通配转换（任意来源）

    fsm.addAnyTransition(E::Error, S::Fault);   // 任何状态收到 Error 都进 Fault

匹配优先级：**精确 (from,event) > 父状态回退 > 通配 ANY**。同键后注册优先，便于覆盖。

### 层次状态（父子继承）

    fsm.setParent(S::Paused, S::Running);
    fsm.addTransition(S::Running, E::Stop, S::Stopped);  // 父定义
    // 处于 Paused 时收到 Stop 会命中父转换（子未定义时回退）
    fsm.addTransition(S::Paused, E::Reset, S::Fault);    // 子可覆盖特定事件
    fsm.isIn(S::Running);   // 层次查询：Paused 时也返回 true

父链不限制为 32 层。查询和事件匹配都从当前状态开始，沿父链逐级向上找，优先选择最近的一层。不要用 `setParent(A, A)` 标记根节点，根节点不指定父状态即可。设置直接或间接环（如已设 A → B，又设 B → A）会在修改前抛出 `std::invalid_argument`，原有关系不变。

## 超时转换

两种驱动方式，按工程选择：

**① 主循环 tick（确定性、无线程，嵌入式首选）**

    // 逻辑时钟初值为 0。若使用绝对毫秒，先对齐时基；相对启动时间可从 0 开始。
    fsm.tick(start_ms);
    fsm.addTransition(S::Idle, E::Timeout, S::Fault);
    fsm.addTimeout(S::Idle, 100, E::Timeout);
    fsm.tick(now_ms);        // 主循环用单调毫秒驱动；到期自动 dispatch，返回触发数

进入状态即启动计时；自转换会**重新计时**（防抖语义）。给当前状态追加规则，只从最近一次 tick 起为新增项开始计时，不会推迟已有项。tick 先收集本轮所有到期事件，再逐条派发，因此前一事件已切换状态时后一事件可能在新状态处理。

**遇到回调异常怎么办？** 例如 A、B 两个超时都在 10 ms 到期，派发 A 时抛出异常，`tick(10)` 立即停止并向外抛出：

- A 已尝试过，可能产生了副作用，状态机不会自动重试它。若仍在原来的计时世代，未尝试的 B 会留到下次 `tick` 优先派发。捕获异常、处理业务错误后，继续按单调时间调用 `tick` 即可。
- 若已提交转换（包括自转换），或调用过 `forceState`，新计时已经生效。此时不会把旧批次的 B 塞入新计时表，即使当前状态名与之前相同。
- 这条恢复规则只适用于手动 `tick` 尚未尝试的事件。回调里重入派发且已经排队的事件仍按下文的重入队列异常规则处理。

**② TimerWheel 适配器（真实时钟自动驱动）**

    #include "StateMachine/StateMachineTimer.h"
    LSX_LIB::Timer::TimerWheel timers; timers.start();
    LSX_LIB::StateMachine::TimerDriven<decltype(fsm), S, E> driven(fsm, timers);
    if (!driven.tryAutoTimeout(S::Idle, 1000, E::Timeout)) {
        // 检查 TimerWheel 是否已启动、延迟是否有效。
    }

同一状态可登记多条独立规则。旧接口 autoTimeout 不返回结果，新代码优先使用 tryAutoTimeout。非当前状态登记成功表示已保存规则，真正进入该状态后可用 schedulingOk() 查询本次安排结果；成功并不保证定时器之后不会被取消或关闭。转换或恢复会取消旧状态尚未执行的规则，并按新状态重新装载。定时器回调运行在 TimerWheel 工作线程；dispatch 本身线程安全，但业务 Context 若跨线程访问需自行同步。

## 可观测性

    fsm.onTransition([](const S& from, const E& e, const S& to, TransitionResult r) {
        // 每次尝试（含失败/守卫拒绝）都会回调
    });

    fsm.setHistoryLimit(64);         // 环形历史，默认 64
    const auto& h = fsm.history();  // 含 from/event/to/time_ms/guard_rejected
    fsm.toDot();                     // 导出 Graphviz DOT（含层次边、当前状态标记）

在状态转换暂停时创建 `TimerDriven`，并在状态机回调外销毁它。状态机与 TimerWheel 的生命周期应覆盖适配器。销毁适配器会取消尚未派发的超时，并等待正在执行的定时派发完成。

## 重入与并发

- 动作回调里再次 dispatch(e)：事件入队，返回 Busy，由当前派发泵继续处理，**不递归**。
- 所有公开方法由 recursive_mutex 保护；多线程 dispatch 串行执行（并发测试 4×100 事件全过）。

- 对无匹配事件，观察者收到的结果与本次派发返回值一致。在观察者中调用 `setStrict` 会改变后续事件的匹配策略，不会改变本次结果。
- 外层 dispatch 返回首个事件的结果，不会被重入排队的后续事件覆盖。dispatchIf 只在入队时同步检查谓词，不保存调用方的栈引用。等待期间如果发生状态切换、自转换或强制恢复，已入队的条件事件会被丢弃；如果业务条件还会单独变化，请在 guard 中检查。

## 错误处理

守卫、出口或转移动作抛出异常时，新状态尚未提交；入口和普通观察者执行前，状态、计时器和历史已经更新，抛出异常不会回退这些更新（入口异常还会跳过后续普通观察者）。异常向调用者传播，同时清空本轮未处理的重入队列。业务 Context 已产生的副作用不会自动回滚。

dispatch() 返回 TransitionResult：

| 值 | 含义 |
|----|------|
| Ok | 完成一次转换（含自转换） |
| NoTransition | 无匹配转换（宽容模式，默认） |
| StrictError | 严格模式下无匹配（setStrict(true)） |
| GuardRejected | 守卫拒绝 |
| Busy | 动作内重入派发，已排队 |

## 状态类型支持

- 枚举类（推荐）：enum class S { ... }
- 字符串：StateMachine<std::string, std::string, Ctx>
- 整数：StateMachine<int, int, Ctx>
- 自定义类型：状态和事件均使用可复制、可用 `==` 判等的值类型；状态还需要可赋值，且提供 `std::hash` 特化或将自定义哈希器类型作为第 4 个模板参数。相等的状态必须有相同哈希值。事件目前仅做相等比较，第 5 个事件哈希器参数为兼容保留。
- 注册转换、父状态、入口/出口和超时，以及派发与读取历史都不要求键有默认构造函数。若自己默认构造独立的 `StateNode`、`Transition` 或 `HistoryEntry` 记录，未传入的键字段仍需能默认构造。
- 无参 `toDot()` 支持枚举、可隐式转为 `std::string` 或可显式转为 `std::int64_t` 的键。若不能这样转换，或默认转换会让不同状态重名，改用 `toDotWith(状态命名函数, 事件命名函数)`。这两个函数接收键的常量引用，返回稳定的 `std::string`，不要在其中修改状态机。不同状态的名字须唯一。引号、反斜杠和换行由库转义。

下面的键只有显式构造函数，无须添加虚构的“默认 ID”。这段代码可放在已包含状态机头文件的 `main()` 中：

```cpp
struct Id {
    explicit Id(int n) : value(n) {}
    int value;
    bool operator==(const Id& rhs) const { return value == rhs.value; }
};
struct IdHash {
    std::size_t operator()(const Id& id) const { return std::hash<int>{}(id.value); }
};
struct Context {} context;
LSX_LIB::StateMachine::StateMachine<Id, Id, Context, IdHash> machine(Id(1), context);
machine.addTransition(Id(1), Id(7), Id(2));
machine.dispatch(Id(7));  // 当前状态变为 Id(2)
const auto graph = machine.toDotWith(
    [](const Id& s) { return "state" + std::to_string(s.value); },
    [](const Id& e) { return "event" + std::to_string(e.value); });
```

## 常见错误用法与规避

1. **Context 生命周期**：状态机持有 Context&，上下文必须活得比状态机久。
2. **在动作里做重活**：动作在 dispatch 调用者线程串行执行，重逻辑请投递线程池。
3. **通配转换遮住精确逻辑**：注册顺序上精确优先，但通配仍会捕获所有未定义事件——先用精确覆盖关键路径。
4. **超时与状态进入不同步**：addTimeout 对当前状态立即生效；forceState() 恢复时同步重置手动及自动计时，不触发业务动作、普通观察者或历史。
5. **TimerDriven 与 tick 混用**：二选一，避免同一状态被两条超时路径重复触发。
