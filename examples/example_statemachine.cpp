/**
 * @file example_statemachine.cpp
 * @brief LIBLSX StateMachine 模块使用示例
 *
 * 演示内容：
 *   1. 基本转换（表驱动 + 运行时注册）
 *   2. 守卫（guard）与动作（action / onEntry / onExit）
 *   3. 通配 ANY 转换 与 层次状态（父子回退）
 *   4. 超时转换（tick 驱动）
 *   5. 观察钩子、历史快照、严格模式与 toDot() 导出
 *
 * 关键点：
 *   - State/Event 可为枚举/字符串/整数；Context 是业务上下文引用（生命周期须长于状态机）。
 *   - dispatch 返回值区分 成功/无转换/守卫拒绝/严格错误/排队。
 *   - 动作内部再次 dispatch 会排队（返回 Busy）而非递归，避免重入。
 */

#include "example_check.h"

#include "StateMachine/StateMachine.h"

#include <iostream>
#include <string>

namespace sm = LSX_LIB::StateMachine;

// 状态 / 事件 / 上下文
enum class S { Idle, Running, Paused, Stopped };
enum class E { Start, Pause, Resume, Stop, Timeout, Reset };

struct Ctx {
    int ticks = 0;
};

// 打印状态名（演示用）
static const char* name(S s)
{
    switch (s) {
        case S::Idle: return "Idle";
        case S::Running: return "Running";
        case S::Paused: return "Paused";
        case S::Stopped: return "Stopped";
    }
    return "?";
}

int main() try
{
    std::cout << "===== StateMachine 状态机示例 =====\n";

    Ctx ctx;
    int attempts = 0;
    sm::StateMachine<S, E, Ctx> fsm(S::Idle, ctx);
    fsm.onTransition([&](S, E, S, sm::TransitionResult) { ++attempts; });
    fsm.setHistoryLimit(3);

    // ---- 1) 注册转换（表驱动，运行时可扩展）----
    fsm.addTransition(S::Idle, E::Start, S::Running);
    fsm.addTransition(S::Running, E::Pause, S::Paused);
    fsm.addTransition(S::Paused, E::Resume, S::Running);
    // 守卫：只在 ticks < 3 时允许停止，否则拒绝
    fsm.addTransition(S::Running, E::Stop, S::Stopped,
                      [](Ctx& c) { return c.ticks < 3; });

    // ---- 2) 状态入口/出口动作 ----
    fsm.onEntry(S::Running, [](Ctx& c) { c.ticks = 0; std::cout << "  [entry] 进入 Running，ticks 清零\n"; });
    fsm.onExit(S::Running, [](Ctx&) { std::cout << "  [exit] 离开 Running\n"; });

    // ---- 3) 通配 ANY 转换：任何状态收到 Reset 都回 Idle ----
    fsm.addAnyTransition(E::Reset, S::Idle);
    fsm.setParent(S::Paused, S::Running); // Paused 没有 Stop 转换时查找父状态。
    example::check(fsm.transitionCount() == 5, "精确与通配转换条数");

    // ---- 4) 派发事件并观察结果 ----
    auto r1 = fsm.dispatchIf(E::Start, [](S current) { return current == S::Idle; });
    std::cout << "  dispatch(Start) -> " << (r1 == sm::TransitionResult::Ok ? "Ok" : "其他")
              << "，当前状态 " << name(fsm.currentState()) << "\n";

    example::check(r1 == sm::TransitionResult::Ok && fsm.currentState() == S::Running,
                   "启动并进入 Running");
    ctx.ticks = 3;
    example::check(fsm.dispatch(E::Stop) == sm::TransitionResult::GuardRejected, "守卫拒绝转换");
    example::check(fsm.dispatch(E::Pause) == sm::TransitionResult::Ok && fsm.isIn(S::Running),
                   "Paused 属于 Running 层次");
    ctx.ticks = 2;
    auto r2 = fsm.dispatch(E::Stop);   // ticks=2 < 3，守卫通过
    std::cout << "  dispatch(Stop, ticks=2) -> "
              << (r2 == sm::TransitionResult::Ok ? "Ok" : "GuardRejected")
              << "，当前状态 " << name(fsm.currentState()) << "\n";

    // ---- 5) 超时转换（tick 驱动）----
    sm::StateMachine<S, E, Ctx> fsm2(S::Idle, ctx);
    fsm2.addTimeout(S::Idle, 100, E::Timeout);
    fsm2.addTransition(S::Idle, E::Timeout, S::Stopped);
    example::check(fsm2.tick(50) == 0 && fsm2.tick(150) == 1 && fsm2.currentState() == S::Stopped,
                   "tick 在到期后触发状态转换");

    example::check(r2 == sm::TransitionResult::Ok && fsm.currentState() == S::Stopped,
                   "从 Paused 使用父状态的 Stop 转换");
    example::check(fsm.dispatch(E::Reset) == sm::TransitionResult::Ok && fsm.currentState() == S::Idle,
                   "通配 Reset 转换");
    const auto snapshot = fsm.history();
    example::check(snapshot.size() == 3 && snapshot.front().event == E::Pause &&
                   snapshot.back().event == E::Reset && attempts == 5,
                   "保留最近三条历史，观察者也看到被守卫拒绝的尝试");
    fsm.clearHistory();
    example::check(fsm.historySize() == 0 && snapshot.size() == 3, "清空历史不影响已取得的快照");
    example::check(fsm.dispatch(E::Resume) == sm::TransitionResult::NoTransition, "默认宽容模式");
    fsm.setStrict(true);
    example::check(fsm.dispatch(E::Resume) == sm::TransitionResult::StrictError && attempts == 7,
                   "严格模式下报告缺失的转换");
    fsm.forceState(S::Paused); // 仅作恢复；不触发转换动作、观察者和历史。
    example::check(fsm.currentState() == S::Paused && attempts == 7 && fsm.historySize() == 0,
                   "恢复状态不触发转换");

    // ---- 6) 导出 DOT ----
    const auto dot = fsm.toDot();
    example::check(dot.find("digraph") != std::string::npos && dot.find("dotted") != std::string::npos,
                   "DOT 图包含层次关系");
    example::check(dot.find("\"S0\" -> \"S1\"") != std::string::npos, "转换边与节点 ID 一致");
    std::cout << "  ---- toDot() ----\n" << dot;

    return 0;
}
catch (const std::exception& error)
{
    return example::fail(error);
}
