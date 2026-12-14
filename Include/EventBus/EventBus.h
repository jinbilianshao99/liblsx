/**
 * @file EventBus.h
 * @brief LIBLSX 工具库 - 事件总线模块
 * @details 提供 LSX_LIB::EventBus 命名空间下的类型安全发布-订阅机制：
 *  - EventBus：按事件类型（任意可拷贝类型，通常为 struct）分发事件；
 *  - Subscription：订阅句柄（RAII + 手动 unsubscribe 均可），析构自动退订。
 *
 * publish 在调用者线程同步分发。需要异步处理时可在回调中投递到 ThreadPool。
 *
 * @author 连思鑫（jinbilianshao）
 * @date 2026-11-10
 * @version 1.0
 *
 * ### 使用示例
 * @code
 * struct SensorData { int id; double value; };
 *
 * LSX_LIB::EventBus::EventBus bus;
 *
 * auto sub = bus.subscribe<SensorData>([](const SensorData& e) {
 *     // 处理事件
 * });
 *
 * bus.publish(SensorData{1, 3.14});
 *
 * sub.unsubscribe();  // 或让 Subscription 析构自动退订
 * @endcode
 */
#pragma once

#include <utility>
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <typeindex>
#include <unordered_map>
#include <vector>

namespace LSX_LIB {
namespace EventBus {

class EventBus;

/**
 * @class Subscription
 * @brief 订阅句柄：RAII 语义 + 手动退订 + 有效性检查
 * @details 拷贝出的句柄共享订阅状态。任何一个副本析构或手动退订都会解除订阅。
 * 句柄初始化后可并发调用 unsubscribe 和 isValid；移动、赋值、析构需要独占。
 * 总线销毁前停止所有并发操作；退订不是在途回调的完成屏障。
 */
class Subscription
{
public:
    Subscription() = default;

    /// 析构时自动退订（若仍有效且未退订）
    ~Subscription()
    {
        unsubscribe();
    }

    Subscription(const Subscription& other) = default;
    Subscription& operator=(const Subscription& other) noexcept
    {
        if (this != &other)
        {
            if (state_ != other.state_)
                unsubscribe();
            bus_ = other.bus_;
            type_ = other.type_;
            id_ = other.id_;
            state_ = other.state_;
        }
        return *this;
    }

    Subscription(Subscription&& other) noexcept
        : bus_(other.bus_), type_(other.type_), id_(other.id_), state_(std::move(other.state_))
    {
        other.bus_ = nullptr;
        other.id_ = 0;
    }

    Subscription& operator=(Subscription&& other) noexcept
    {
        if (this != &other)
        {
            if (state_ != other.state_)
                unsubscribe();
            bus_ = other.bus_;
            type_ = other.type_;
            id_ = other.id_;
            state_ = std::move(other.state_);
            other.bus_ = nullptr;
            other.id_ = 0;
        }
        return *this;
    }

    /// 手动退订（幂等）——实现见文件底部（需要 EventBus 完整类型）
    void unsubscribe();

    /// 订阅是否仍有效（未退订且事件总线未销毁）
    bool isValid() const
    {
        return bus_ && id_ != 0 && (!state_ || !state_->load());
    }

private:
    friend class EventBus;

    Subscription(EventBus* bus, std::type_index type, std::uint64_t id,
                 std::shared_ptr<std::atomic<bool>> state)
        : bus_(bus), type_(type), id_(id), state_(std::move(state)) {}

    EventBus* bus_ = nullptr;
    std::type_index type_ = typeid(void);
    std::uint64_t id_ = 0;
    std::shared_ptr<std::atomic<bool>> state_;  // 多句柄共享退订标志
};

/**
 * @class EventBus
 * @brief 类型安全的事件发布-订阅总线
 * @details 按事件类型 T（任意可拷贝类型）维护订阅回调列表。publish 在调用者
 * 线程同步分发；不同线程同时发布时同一回调可能并发执行。
 * 如需异步请结合 Timer/ThreadPool 在回调中投递。
 * 订阅回调内 publish/subscribe/unsubscribe 均安全（回调在锁外执行）。
 * 事件类型推荐使用自定义 struct（如 SensorData{...}）而非裸基本类型，
 * 以获得类型安全与可读性。
 */
class EventBus
{
public:
    EventBus() = default;
    ~EventBus()
    {
        // 先使所有句柄失效，再在锁外释放闭包（捕获对象可能持有其他句柄）。
        decltype(handlers_) retired;
        {
            std::lock_guard<std::mutex> lk(mtx_);
            destroyed_ = true;
            for (const auto& item : handlers_)
                for (const auto& h : item.second.live)
                    h->cancelled->store(true, std::memory_order_release);
            retired.swap(handlers_);
        }
    }

    EventBus(const EventBus&) = delete;
    EventBus& operator=(const EventBus&) = delete;

    /**
     * @brief 订阅指定类型事件
     * @tparam T 事件类型（任意可拷贝类型）
     * @param handler 事件处理回调，在 publish 调用者线程同步执行
     * @return 订阅句柄，析构或 unsubscribe() 退订；空处理器返回无效句柄
     */
    template <typename T>
    [[nodiscard]] Subscription subscribe(std::function<void(const T&)> handler)
    {
        if (!handler) return {};
        const std::type_index type(typeid(T));
        auto state = std::make_shared<std::atomic<bool>>(false);
        auto entry = std::make_shared<Handler>();
        entry->cancelled = state;
        entry->func = [fn = std::move(handler)](const void* ev) {
            fn(*static_cast<const T*>(ev));
        };
        // 只提交一个节点。若分配失败，局部 entry 会在解锁后释放。
        {
            std::lock_guard<std::mutex> lk(mtx_);
            if (destroyed_ || next_id_ == 0) return {};
            auto& bucket = handlers_[type];
            entry->id = next_id_;
            bucket.live.push_back(entry);
            ++next_id_;
            bucket.snapshot.reset();
        }
        return Subscription(this, type, entry->id, std::move(state));
    }

    /**
     * @brief 在调用者线程按订阅顺序同步分发。回调抛异常时停止本次分发并向上传播。
     * @details 只跳过尚未通过退订检查的回调；退订不等待已通过检查的调用。
     */
    template <typename T>
    void publish(const T& event)
    {
        std::shared_ptr<const HandlerList> snapshot;
        {
            std::lock_guard<std::mutex> lk(mtx_);
            auto it = handlers_.find(std::type_index(typeid(T)));
            if (it == handlers_.end()) return;
            // 同一类型的订阅关系未变时，后续发布共用只读快照。
            auto& b = it->second;
            if (!b.snapshot) b.snapshot = std::make_shared<const HandlerList>(b.live);
            snapshot = b.snapshot;
        }
        for (const auto& h : *snapshot)
            if (!h->cancelled->load(std::memory_order_acquire))
                h->func(static_cast<const void*>(std::addressof(event)));
    }

    /// @brief 当前某事件类型的订阅者数量（0 = 无）
    template <typename T>
    std::size_t subscriberCount() const
    {
        std::lock_guard<std::mutex> lk(mtx_);
        auto it = handlers_.find(std::type_index(typeid(T)));
        return it == handlers_.end() ? 0 : it->second.live.size();
    }

private:
    friend class Subscription;

    struct Handler
    {
        std::uint64_t id = 0;
        std::shared_ptr<std::atomic<bool>> cancelled;
        std::function<void(const void*)> func;
    };
    using HandlerList = std::vector<std::shared_ptr<Handler>>;
    struct Bucket
    {
        HandlerList live;
        std::shared_ptr<const HandlerList> snapshot;
    };

    void unsubscribeById(std::type_index type, std::uint64_t id)
    {
        std::shared_ptr<Handler> retired;
        std::shared_ptr<const HandlerList> old_snapshot;
        {
            std::lock_guard<std::mutex> lk(mtx_);
            const auto it = handlers_.find(type);
            if (it == handlers_.end()) return;
            auto& list = it->second.live;
            const auto handler = std::find_if(list.begin(), list.end(),
                [id](const auto& h) { return h->id == id; });
            if (handler == list.end()) return;
            retired = std::move(*handler);
            old_snapshot.swap(it->second.snapshot);
            list.erase(handler);
            if (list.empty()) handlers_.erase(it);
        }
    }

    mutable std::mutex mtx_;
    std::unordered_map<std::type_index, Bucket> handlers_;
    std::uint64_t next_id_ = 1;
    bool destroyed_ = false;
};

// ---------- Subscription 需要完整 EventBus 类型的成员实现 ----------

inline void Subscription::unsubscribe()
{
    if (bus_ && id_ != 0)
    {
        // 用 state_ 的 expired 标志保证多份句柄只退订一次
        if (state_ && !state_->exchange(true, std::memory_order_acq_rel))
        {
            bus_->unsubscribeById(type_, id_);
        }
    }
}

} // namespace EventBus
} // namespace LSX_LIB
