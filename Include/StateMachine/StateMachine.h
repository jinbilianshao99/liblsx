/**
 * @file StateMachine.h
 * @brief LIBLSX 工具库 - 通用可扩展有限状态机（FSM）
 * @details 提供 LSX_LIB::StateMachine 命名空间下的 StateMachine<State, Event, Context>：
 *
 *  - **泛型**：State / Event 可用可复制、可赋值、可判等的类型；State 还需哈希器；
 *    Context 为业务上下文引用，守卫/动作直接访问。
 *  - **表驱动 + 运行时扩展**：addTransition 动态注册；支持精确 (from,event)、
 *    (ANY,event) 通配、以及 (from,event) 未命中时的父状态回退（层次状态机）。
 *  - **守卫与动作**：guard(Context&) -> bool；action(Context&) -> void；
 *    每个状态可设 onEntry / onExit；全局 onTransition 观察钩子。
 *  - **超时转换**：addTimeout(from, ms, event) 注册定时事件；由外部调用
 *    tick(now_ms) 驱动（无内部线程，嵌入式友好，也便于确定性测试）。
 *  - **可观测**：有限长度转换历史、toDot() 导出 Graphviz、统计与事件队列。
 *  - **重入安全**：动作内部可再次 dispatch（事件排队而非递归执行）；
 *    内部用 std::recursive_mutex 保护，避免回调重入死锁。
 *  - **错误风格**：dispatch 返回 TransitionResult，区分成功/无转换/守卫拒绝/严格模式错误。
 *
 * @author 连思鑫（jinbilianshao）
 * @date 2026-11-11
 * @version 1.0
 *
 * ### 最小示例
 * @code
 * enum class S { Idle, Running, Stopped };
 * enum class E { Start, Stop };
 * struct Ctx { int ticks = 0; };
 *
 * Ctx ctx;
 * LSX_LIB::StateMachine::StateMachine<S, E, Ctx> fsm(S::Idle, ctx);
 * fsm.addTransition(S::Idle, E::Start, S::Running);
 * fsm.addTransition(S::Running, E::Stop, S::Stopped);
 * fsm.onEntry(S::Running, [](Ctx& c) { c.ticks = 0; });
 * fsm.dispatch(E::Start);   // -> Running
 * @endcode
 */
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <list>
#include <mutex>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

namespace LSX_LIB {
namespace StateMachine {

/// 转换结果
enum class TransitionResult : std::uint8_t
{
    Ok,              ///< 成功完成一次转换（含自转换）
    NoTransition,    ///< 当前状态 + 事件无匹配转换（宽容模式）
    GuardRejected,   ///< 匹配到转换但守卫返回 false
    StrictError,     ///< 严格模式下无匹配转换（视为错误）
    Busy             ///< 事件正在派发中，已排队（重入保护）
};

/// 通配状态标记：注册 (ANY, event) 转换，任何来源状态都可命中
template <typename State>
struct AnyState
{
    static constexpr bool is_any = true;
};

/// 状态节点（层次支持）
template <typename State, typename Event, typename Context>
struct StateNode
{
    using Action = std::function<void(Context&)>;

    State id{};
    State parent{};                 ///< 父状态（无父时等于 id 自身）
    bool has_parent = false;
    Action on_entry;
    Action on_exit;
};

/// 转换定义
template <typename State, typename Event, typename Context>
struct Transition
{
    using Guard = std::function<bool(Context&)>;
    using Action = std::function<void(Context&)>;

    State from{};
    Event event{};
    State to{};
    bool any_from = false;          ///< true = 通配来源
    Guard guard;                    ///< 可空
    Action action;                  ///< 可空（转移动作）
};

/// 转换历史记录
template <typename State, typename Event>
struct HistoryEntry
{
    State from{};
    Event event{};
    State to{};
    std::int64_t time_ms = 0;
    bool guard_rejected = false;
};

/**
 * @class StateMachine
 * @brief 通用有限状态机
 *
 * @tparam State 状态类型（可复制、赋值、判等，有哈希器；不要求默认构造）
 * @tparam Event 事件类型（可复制、判等；不要求默认构造）
 * @tparam Context 业务上下文类型
 * @tparam StateHash 状态哈希器，默认 std::hash<State>
 * @tparam EventHash 保留的事件哈希器类型参数（目前事件只按相等性查找）
 *
 * ### 线程安全 (@thread_safety)
 * 所有公开方法由内部 recursive_mutex 保护，多线程可安全调用；
 * dispatch 采用"事件队列 + 单线程泵"模型，动作回调在调用者线程串行执行，
 * 因此动作内部再次 dispatch 不会递归执行，而是排队后由当前泵继续处理。
 */
template <typename State, typename Event, typename Context,
          typename StateHash = std::hash<State>, typename EventHash = std::hash<Event>>
class StateMachine
{
public:
    using Guard = std::function<bool(Context&)>;
    using Action = std::function<void(Context&)>;
    using Observer = std::function<void(const State& from, const Event& e,
                                        const State& to, TransitionResult)>;
    using TransitionT = Transition<State, Event, Context>;
    using StateNodeT = StateNode<State, Event, Context>;
    using HistoryT = HistoryEntry<State, Event>;

    /// @param initial 初始状态
    /// @param ctx 业务上下文引用（生命周期须长于状态机）
    /// @param strict true = 无匹配转换返回 StrictError；false = 返回 NoTransition
    explicit StateMachine(State initial, Context& ctx, bool strict = false)
        : current_(initial), ctx_(ctx), strict_(strict), time_ms_(0) {}

    // ---- 配置（运行时可扩展） ----

    /// 注册父子关系：子状态未定义的转换会回退到父状态的转换
    /// 自环及间接环在改写前抛出 std::invalid_argument。
    void setParent(State child, State parent)
    {
        std::lock_guard<std::recursive_mutex> lk(mtx_);
        if (isInHierarchy(parent, child))
            throw std::invalid_argument("StateMachine: parent cycle");
        auto& node = ensureNode(child);
        node.parent = parent;
        node.has_parent = true;
    }

    /// 配置 onEntry / onExit
    void onEntry(State s, Action a)
    {
        std::lock_guard<std::recursive_mutex> lk(mtx_);
        ensureNode(s).on_entry = std::move(a);
    }
    void onExit(State s, Action a)
    {
        std::lock_guard<std::recursive_mutex> lk(mtx_);
        ensureNode(s).on_exit = std::move(a);
    }

    /// 注册转换（精确来源）。同 (状态, 事件) 多条规则按后注册优先尝试，
    /// 守卫在锁内调用，若拒绝则继续尝试后续候选、父状态或通配规则。
    void addTransition(State from, Event e, State to,
                       Guard guard = {}, Action action = {})
    {
        std::lock_guard<std::recursive_mutex> lk(mtx_);
        transitions_.push_back({from, e, to, false, std::move(guard), std::move(action)});
    }

    /// 注册通配转换（任何来源状态收到 e 都转到 to）
    void addAnyTransition(Event e, State to,
                          Guard guard = {}, Action action = {})
    {
        std::lock_guard<std::recursive_mutex> lk(mtx_);
        // 通配时 from 不参与匹配；用已有的 to 填充，不要求 State 默认构造。
        transitions_.push_back({to, e, to, true, std::move(guard), std::move(action)});
    }

    /// 注册超时：进入 from 后累计 ms 毫秒自动派发 event
    void addTimeout(State from, std::int64_t ms, Event e)
    {
        std::lock_guard<std::recursive_mutex> lk(mtx_);
        TimeoutDef td{from, ms, e};
        timeouts_.push_back(td);
        // 若当前就处于该状态，立即启动计时
        if (equal(from, current_))
        {
            try { active_timeouts_.push_back(makeActive(td)); }
            catch (...) { timeouts_.pop_back(); throw; }
        }
    }

    /// 全局观察钩子（每次尝试转换后调用，含失败）
    void onTransition(Observer obs)
    {
        std::lock_guard<std::recursive_mutex> lk(mtx_);
        observers_.push_back(std::move(obs));
    }

    void setStrict(bool strict)
    {
        std::lock_guard<std::recursive_mutex> lk(mtx_);
        strict_ = strict;
    }

    // ---- 驱动 ----

    /// 派发事件。若在动作回调内部调用，会排队（返回 Busy）而非递归执行。
    TransitionResult dispatch(Event e)
    {
        std::lock_guard<std::recursive_mutex> lk(mtx_);
        return enqueue(std::move(e), false);
    }

    /// 谓词仅在入队时调用；若实际处理时状态已重新进入（含自转换），丢弃排队事件。
    template <typename Predicate>
    TransitionResult dispatchIf(Event event, Predicate&& valid)
    {
        std::lock_guard<std::recursive_mutex> lock(mtx_);
        if (!valid(current_)) return TransitionResult::NoTransition;
        return enqueue(std::move(event), true);
    }

    /// 时间驱动（嵌入式主循环里调用）：now_ms 单调递增毫秒
    /// 逻辑钟初值为 0；若使用绝对毫秒数，先 tick(start_ms) 再注册超时。
    /// 返回本次触发的超时事件数量
    std::size_t tick(std::int64_t now_ms)
    {
        std::lock_guard<std::recursive_mutex> lk(mtx_);
        time_ms_ = now_ms;
        // 先摘下整个到期批次，避免回调改写活动表。正常时即使前项切换状态，
        // 剩余事件仍按快照顺序在新状态下派发（计数含未命中的事件）。
        const auto generation = generation_;
        std::list<ActiveTimeout> due;
        for (auto it = active_timeouts_.begin(); it != active_timeouts_.end();)
        {
            auto item = it++;
            if (now_ms >= item->due_ms)
                due.splice(due.end(), active_timeouts_, item);
        }
        const auto count = due.size();
        while (!due.empty())
        {
            try { dispatch(due.front().event); }
            catch (...)
            {
                // 已尝试的事件可能产生业务副作用，不能自动重放。未提交时
                // 仅恢复余项；自转换、forceState 等也会开启全新计时世代。
                due.pop_front();
                if (generation == generation_)
                    active_timeouts_.splice(active_timeouts_.begin(), due);
                throw;
            }
            due.pop_front();
        }
        return count;
    }

    // ---- 查询 ----

    State currentState() const
    {
        std::lock_guard<std::recursive_mutex> lk(mtx_);
        return current_;
    }
    bool isIn(State s) const
    {
        std::lock_guard<std::recursive_mutex> lk(mtx_);
        return isInHierarchy(current_, s);
    }
    std::size_t transitionCount() const
    {
        std::lock_guard<std::recursive_mutex> lk(mtx_);
        return transitions_.size();
    }
    std::size_t historySize() const
    {
        std::lock_guard<std::recursive_mutex> lk(mtx_);
        return history_.size();
    }
    /// 返回历史快照（值拷贝）：旧实现返回锁外引用，调用方在无锁下访问
    /// 与并发写形成数据竞争，与类声明的线程安全矛盾。
    std::deque<HistoryT> history() const
    {
        std::lock_guard<std::recursive_mutex> lk(mtx_);
        return history_;
    }
    void clearHistory()
    {
        std::lock_guard<std::recursive_mutex> lk(mtx_);
        history_.clear();
    }
    void setHistoryLimit(std::size_t n)
    {
        std::lock_guard<std::recursive_mutex> lk(mtx_);
        history_limit_ = n;
        trimHistory();
    }

    /// 导出 Graphviz DOT（含状态、转换、父子关系）
    std::string toDot() const
    {
        return toDotWith([](const State& s) { return keyOf(s); },
                         [](const Event& e) { return keyOf(e); });
    }

    /// 传入两个纯函数，分别返回唯一稳定的状态名和事件标签（std::string）。
    template <typename StateName, typename EventName>
    std::string toDotWith(StateName stateName, EventName eventName) const
    {
        std::lock_guard<std::recursive_mutex> lk(mtx_);
        const auto nameOf = [&](const State& s) { return escapeDot(stateName(s)); };
        std::ostringstream out;
        out << "digraph fsm {\n";
        out << "  rankdir=LR;\n";
        out << "  \"ANY\" [label=\"ANY\", shape=box, style=dashed];\n";
        // 节点
        std::vector<State> seen;
        auto addNode = [&](const State& s) {
            for (const auto& x : seen) if (equal(x, s)) return;
            seen.push_back(s);
            // 修复：旧实现把 shape 嵌进 label 并多出一个 ]，
            // 输出 "S42" [label="Running" [shape=doublecircle]] —— Graphviz 无法解析。
            // 正确写法是同一属性列表内并列 label 与 shape。
            out << "  \"S" << nameOf(s) << "\" [label=\"" << nameOf(s)
                << "\"" << (equal(s, current_) ? ", shape=doublecircle" : "") << "];\n";
        };
        addNode(current_);
        for (const auto& [k, node] : nodes_) { (void)k; addNode(node.id); if (node.has_parent) addNode(node.parent); }
        for (const auto& t : transitions_) { if (!t.any_from) addNode(t.from); addNode(t.to); }
        // 层次边
        for (const auto& [k, node] : nodes_)
        {
            (void)k;
            if (node.has_parent)
                out << "  \"S" << nameOf(node.id) << "\" -> \"S"
                    << nameOf(node.parent) << "\" [style=dotted];\n";
        }
        // 转换边（通配转换用 ANY 节点表示任意来源）
        for (const auto& t : transitions_)
        {
            out << "  \"" << (t.any_from ? std::string("ANY") : "S" + nameOf(t.from))
                << "\" -> \"S" << nameOf(t.to)
                << "\" [label=\"" << escapeDot(eventName(t.event))
                << (t.guard ? " [g]" : "") << "\"];\n";
        }
        out << "}\n";
        return out.str();
    }

    /// 手动强制设置状态（不触发动作/历史，仅用于恢复/测试）
    void forceState(State s)
    {
        std::lock_guard<std::recursive_mutex> lk(mtx_);
        commitState(s);
    }

private:
    template <typename, typename, typename> friend class TimerDriven;
    struct QueuedEvent
    {
        Event event;
        bool conditional;
        std::uint64_t generation;
    };

    // 只返回首个事件的结果；动作/回调抛出时丢弃本轮尚未处理的重入事件。
    TransitionResult enqueue(Event e, bool conditional)
    {
        queue_.push_back({std::move(e), conditional, generation_});
        if (pumping_) return TransitionResult::Busy;
        pumping_ = true;
        struct PumpGuard {
            StateMachine& owner;
            ~PumpGuard() { owner.queue_.clear(); owner.pumping_ = false; }
        } cleanup{*this};
        TransitionResult first = TransitionResult::NoTransition;
        bool initial = true;
        while (!queue_.empty())
        {
            auto cur = std::move(queue_.front());
            queue_.pop_front();
            if (cur.conditional && cur.generation != generation_) continue;
            const auto result = processOne(cur.event);
            if (initial) first = result;
            initial = false;
        }
        return first;
    }

    struct TimeoutDef
    {
        State from{};
        std::int64_t ms = 0;
        Event event{};
    };
    struct ActiveTimeout
    {
        std::int64_t due_ms = 0;
        Event event{};
    };

    bool equal(const State& a, const State& b) const { return a == b; }

    StateNodeT& ensureNode(const State& s)
    {
        auto it = nodes_.find(s);
        if (it != nodes_.end()) return it->second;
        return nodes_.emplace(s, StateNodeT{s, s, false, {}, {}}).first->second;
    }

    // 先访问自身，再按最近到最远访问父状态。每条边都需要一个已登记的
    // 子节点，故最多走 nodes_.size() 条边（根节点本身无需登记）。
    template <typename Match>
    bool matchHierarchy(const State& start, Match match) const
    {
        if (match(start)) return true;
        auto it = nodes_.find(start);
        for (auto remaining = nodes_.size(); remaining > 0; --remaining)
        {
            if (it == nodes_.end() || !it->second.has_parent) break;
            const State& parent = it->second.parent;
            if (match(parent)) return true;
            it = nodes_.find(parent);
        }
        return false;
    }

    bool isInHierarchy(const State& child, const State& ancestor) const
    {
        return matchHierarchy(child, [&](const State& s) { return equal(s, ancestor); });
    }

    /// 按优先顺序（精确 → 父状态 → 通配，同层后注册优先）选择第一条无守卫或守卫通过的转换。
    /// 先在不调用守卫的前提下收集候选下标，避免守卫重入 addTransition 导致迭代器/指针失效。
    /// 若 guard 内重入调用 forceState() 改变 generation_，则中止本次选择并设 aborted=true。
    void selectTransition(const State& from, const Event& e, std::uint64_t gen,
                          bool& matched, bool& aborted, bool& found,
                          State& outTo, Action& outAction)
    {
        matched = false;
        aborted = false;
        found = false;
        std::vector<std::size_t> candidates;
        matchHierarchy(from, [&](const State& s) {
            // 同一层级后注册优先，便于覆盖。
            for (std::size_t i = transitions_.size(); i > 0; --i)
            {
                const auto& tr = transitions_[i - 1];
                if (!tr.any_from && equal(tr.from, s) && tr.event == e)
                    candidates.push_back(i - 1);
            }
            return false;
        });
        // 精确和父规则均未通过时尝试通配
        for (std::size_t i = transitions_.size(); i > 0; --i)
        {
            const auto& tr = transitions_[i - 1];
            if (tr.any_from && tr.event == e)
                candidates.push_back(i - 1);
        }
        matched = !candidates.empty();
        for (const std::size_t idx : candidates)
        {
            if (idx >= transitions_.size()) continue;
            Guard guard = transitions_[idx].guard;
            if (!guard)
            {
                outTo = transitions_[idx].to;
                outAction = transitions_[idx].action;
                found = true;
                return;
            }
            if (guard(ctx_))
            {
                if (generation_ != gen) { aborted = true; return; }
                if (idx >= transitions_.size()) continue;
                outTo = transitions_[idx].to;
                outAction = transitions_[idx].action;
                found = true;
                return;
            }
            if (generation_ != gen) { aborted = true; return; }
        }
    }

    TransitionResult processOne(Event e)
    {
        State from = current_;
        const auto gen = generation_;
        bool matched = false;
        bool aborted = false;
        bool found = false;
        State to = from;
        Action act;
        selectTransition(from, e, gen, matched, aborted, found, to, act);
        if (aborted)
        {
            notify(from, e, current_, TransitionResult::NoTransition);
            return TransitionResult::NoTransition;
        }
        if (!matched)
        {
            // 观察者可重入 setStrict，但不应改变已经判定的本次结果。
            const auto result = strict_ ? TransitionResult::StrictError
                                        : TransitionResult::NoTransition;
            notify(from, e, from, result);
            return result;
        }
        if (!found)
        {
            HistoryT h{from, e, from, time_ms_, true};
            pushHistory(h);
            notify(from, e, from, TransitionResult::GuardRejected);
            return TransitionResult::GuardRejected;
        }

        // onExit：按 UML 语义，自转换（from==to）同样触发 exit + entry
        {
            Action fn;
            auto it = nodes_.find(from);
            if (it != nodes_.end()) fn = it->second.on_exit;
            if (fn) fn(ctx_);
        }
        if (generation_ != gen)
        {
            notify(from, e, current_, TransitionResult::NoTransition);
            return TransitionResult::NoTransition;
        }
        // 转移动作
        if (act) act(ctx_);
        if (generation_ != gen)
        {
            notify(from, e, current_, TransitionResult::NoTransition);
            return TransitionResult::NoTransition;
        }

        // 提交边界：入口和用户观察者在新状态、计时器与历史一致后才会执行。
        commitState(to);
        pushHistory(HistoryT{from, e, to, time_ms_, false});
        // onEntry
        {
            Action fn;
            auto it = nodes_.find(to);
            if (it != nodes_.end()) fn = it->second.on_entry;
            if (fn) fn(ctx_);
        }

        notify(from, e, to, TransitionResult::Ok);
        return TransitionResult::Ok;
    }

    ActiveTimeout makeActive(const TimeoutDef& td) const
    {
        const auto hi = (std::numeric_limits<std::int64_t>::max)();
        const auto lo = (std::numeric_limits<std::int64_t>::min)();
        const auto due = td.ms > 0 && time_ms_ > hi - td.ms ? hi :
                         td.ms < 0 && time_ms_ < lo - td.ms ? lo : time_ms_ + td.ms;
        return {due, td.event};
    }

    void commitState(const State& target)
    {
        std::list<ActiveTimeout> next;
        for (const auto& td : timeouts_)
            if (equal(td.from, target)) next.push_back(makeActive(td));
        current_ = target;
        ++generation_;
        active_timeouts_.swap(next);
        for (auto& hook : timer_hooks_) hook.second(current_);
    }

    // 仅供 TimerDriven 同步状态使用；forceState 不应通知普通观察者。
    void attachTimer(const void* key, std::function<void(const State&)> hook)
    {
        std::lock_guard<std::recursive_mutex> lock(mtx_);
        hook(current_);
        timer_hooks_.emplace(key, std::move(hook));
    }

    void detachTimer(const void* key)
    {
        std::lock_guard<std::recursive_mutex> lock(mtx_);
        timer_hooks_.erase(key);
    }

    void pushHistory(const HistoryT& h)
    {
        history_.push_back(h);
        trimHistory();
    }
    void trimHistory()
    {
        while (history_.size() > history_limit_) history_.pop_front();
    }
    void notify(const State& from, const Event& e, const State& to, TransitionResult r)
    {
        // Appending keeps references stable. New observers start on the next notification.
        const auto count = observers_.size();
        for (std::size_t i = 0; i < count; ++i)
            if (auto& observer = observers_[i]; observer) observer(from, e, to, r);
    }

    /// 键/名字符串化：枚举走底层整数，字符串直接用
    template <typename T>
    static std::string keyOf(const T& v)
    {
        if constexpr (std::is_enum_v<T>)
            return std::to_string(static_cast<std::int64_t>(v));
        else if constexpr (std::is_convertible_v<T, std::string>)
            return std::string(v);
        else
            return std::to_string(static_cast<std::int64_t>(v));
    }
    static std::string escapeDot(const std::string& name)
    {
        std::string out;
        for (const char c : name)
        {
            switch (c)
            {
                case '\\': case '"': out += '\\'; out += c; break;
                case '\n': out += "\\n"; break;
                case '\r': out += "\\r"; break;
                default: out += c;
            }
        }
        return out;
    }

    mutable std::recursive_mutex mtx_;
    State current_;
    Context& ctx_;
    bool strict_;
    std::int64_t time_ms_;

    std::unordered_map<State, StateNodeT, StateHash> nodes_;
    std::deque<TransitionT> transitions_; // Appends preserve the active transition reference.
    std::vector<TimeoutDef> timeouts_;
    std::list<ActiveTimeout> active_timeouts_;
    std::deque<Observer> observers_;
    std::deque<HistoryT> history_;
    std::size_t history_limit_ = 64;
    std::unordered_map<const void*, std::function<void(const State&)>> timer_hooks_;
    std::uint64_t generation_ = 0;
    std::deque<QueuedEvent> queue_;
    bool pumping_ = false;
};

} // namespace StateMachine
} // namespace LSX_LIB
