/**
 * @file test_eventbus.cpp
 * @brief EventBus 模块深度测试：订阅/发布/退订/多类型/嵌套发布/句柄语义
 */
#include "../tests/test_framework.h"

#include <atomic>
#include <chrono>
#include <future>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "EventBus/EventBus.h"

using namespace LSX_LIB;

namespace
{
struct EvClick { int x; int y; };
struct EvKey { int code; };
struct EvData { std::string payload; };
}

LSX_TEST(EventBus, SubscribeAndPublish) {
    EventBus::EventBus bus;
    std::atomic<int> got_x{-1};
    auto sub = bus.subscribe<EvClick>([&](const EvClick& e) { got_x = e.x; });
    LSX_EXPECT_TRUE(sub.isValid());
    LSX_EXPECT_EQ(bus.subscriberCount<EvClick>(), 1u);
    bus.publish(EvClick{42, 0});
    LSX_EXPECT_EQ(got_x.load(), 42);
}

LSX_TEST(EventBus, PublishWithDeletedAddressOf) {
    struct Event {
        int value;
        const Event* operator&() const = delete;
    };
    EventBus::EventBus bus;
    const Event current{42};
    const Event* seen = nullptr;
    auto sub = bus.subscribe<Event>([&](const Event& e) { seen = std::addressof(e); });
    bus.publish(current);
    LSX_EXPECT_EQ(seen, std::addressof(current));
}

LSX_TEST(EventBus, PublishIgnoresRedirectedAddressOf) {
    struct Event {
        int value;
        const Event* previous;
        const Event* operator&() const { return previous; }
    };
    EventBus::EventBus bus;
    const Event old{1, nullptr};
    const Event current{2, std::addressof(old)};
    const Event* seen = nullptr;
    auto sub = bus.subscribe<Event>([&](const Event& e) { seen = std::addressof(e); });
    bus.publish(current);
    LSX_EXPECT_EQ(seen, std::addressof(current));
    LSX_EXPECT_EQ(seen->value, 2);
}

LSX_TEST(EventBus, MultipleSubscribersAllNotified) {
    EventBus::EventBus bus;
    std::atomic<int> a{0}, b{0};
    auto s1 = bus.subscribe<EvKey>([&](const EvKey&) { ++a; });
    auto s2 = bus.subscribe<EvKey>([&](const EvKey&) { ++b; });
    bus.publish(EvKey{7});
    LSX_EXPECT_EQ(a.load(), 1);
    LSX_EXPECT_EQ(b.load(), 1);
    s1.unsubscribe();
    bus.publish(EvKey{8});
    LSX_EXPECT_EQ(a.load(), 1);   // 已退订不再收
    LSX_EXPECT_EQ(b.load(), 2);   // 仍订阅继续收
}

LSX_TEST(EventBus, TypesAreIsolated) {
    EventBus::EventBus bus;
    std::atomic<int> clicks{0}, keys{0};
    auto s1 = bus.subscribe<EvClick>([&](const EvClick&) { ++clicks; });
    auto s2 = bus.subscribe<EvKey>([&](const EvKey&) { ++keys; });
    bus.publish(EvClick{1, 2});
    bus.publish(EvClick{3, 4});
    bus.publish(EvKey{5});
    LSX_EXPECT_EQ(clicks.load(), 2);
    LSX_EXPECT_EQ(keys.load(), 1);
}

LSX_TEST(EventBus, UnsubscribeStopsDelivery) {
    EventBus::EventBus bus;
    std::atomic<int> n{0};
    {
        auto sub = bus.subscribe<EvData>([&](const EvData&) { ++n; });
        bus.publish(EvData{"a"});
        // sub 在此析构 → 自动退订
    }
    bus.publish(EvData{"b"});
    LSX_EXPECT_EQ(n.load(), 1);  // 只收到析构前的那条
    LSX_EXPECT_EQ(bus.subscriberCount<EvData>(), 0u);
}

LSX_TEST(EventBus, PublishWithNoSubscriberIsNoop) {
    EventBus::EventBus bus;
    bus.publish(EvClick{1, 1});  // 无订阅者，不崩溃
    LSX_EXPECT_EQ(bus.subscriberCount<EvClick>(), 0u);
}

LSX_TEST(EventBus, NestedPublishInsideHandler) {
    EventBus::EventBus bus;
    std::atomic<int> keys_seen{0};
    // 处理 EvClick 时再发布 EvKey
    auto s1 = bus.subscribe<EvClick>([&](const EvClick&) {
        bus.publish(EvKey{1});
    });
    auto s2 = bus.subscribe<EvKey>([&](const EvKey&) { ++keys_seen; });
    bus.publish(EvClick{0, 0});
    LSX_EXPECT_EQ(keys_seen.load(), 1);  // 锁外分发支持嵌套发布
}

LSX_TEST(EventBus, SubscribeInsideHandler) {
    EventBus::EventBus bus;
    std::atomic<bool> new_sub_called{false};
    auto s1 = bus.subscribe<EvClick>([&](const EvClick& e) {
        if (e.x == 0)
        {
            auto s2 = bus.subscribe<EvKey>([&](const EvKey&) { new_sub_called = true; });
            // s2 立即析构退订——只验证回调内 subscribe 不死锁
        }
    });
    bus.publish(EvClick{0, 0});
    bus.publish(EvKey{9});
    LSX_EXPECT_TRUE(!new_sub_called.load());
    LSX_EXPECT_EQ(bus.subscriberCount<EvKey>(), 0u);
}

LSX_TEST(EventBus, UnsubscribeInsideHandler) {
    EventBus::EventBus bus;
    std::atomic<int> called{0};
    // 先声明句柄再订阅（回调需要引用句柄自身退订）
    EventBus::Subscription sub;
    sub = bus.subscribe<EvClick>([&](const EvClick&) {
        ++called;
        sub.unsubscribe();  // 回调里退订自己
    });
    bus.publish(EvClick{1, 1});
    bus.publish(EvClick{2, 2});
    LSX_EXPECT_EQ(called.load(), 1);  // 退订后第二次不再收
}

LSX_TEST(EventBus, CopiedSubscriptionSingleUnsubscribe) {
    EventBus::EventBus bus;
    std::atomic<int> n{0};
    auto sub = bus.subscribe<EvData>([&](const EvData&) { ++n; });
    EventBus::Subscription copy = sub;  // 句柄拷贝共享状态
    auto reassigned = bus.subscribe<EvClick>([](const EvClick&) {});
    reassigned = copy; // 替换已有订阅时，先移除旧类型中的回调。
    LSX_EXPECT_EQ(bus.subscriberCount<EvClick>(), std::size_t(0));
    copy = sub; // 指向同一订阅的赋值不应解除它。
    copy = std::move(reassigned);
    LSX_EXPECT_TRUE(copy.isValid() && !reassigned.isValid());
    copy.unsubscribe();
    sub.unsubscribe();  // 幂等：第二份退订不应出错
    bus.publish(EvData{"x"});
    LSX_EXPECT_EQ(n.load(), 0);
    LSX_EXPECT_EQ(bus.subscriberCount<EvData>(), std::size_t(0));
}

LSX_TEST(EventBus, MovedSubscriptionStillWorks) {
    EventBus::EventBus bus;
    std::atomic<int> n{0};
    EventBus::Subscription sub;
    {
        auto tmp = bus.subscribe<EvData>([&](const EvData&) { ++n; });
        sub = std::move(tmp);
    }
    bus.publish(EvData{"m"});
    LSX_EXPECT_EQ(n.load(), 1);
    LSX_EXPECT_TRUE(sub.isValid());
    EventBus::Subscription moved(std::move(sub));
    LSX_EXPECT_TRUE(!sub.isValid() && moved.isValid());
    moved.unsubscribe();
    LSX_EXPECT_EQ(bus.subscriberCount<EvData>(), std::size_t(0));
}

LSX_TEST(EventBus, ConcurrentPublishDeliversAllEvents) {
    EventBus::EventBus bus;
    std::atomic<int> total{0};
    auto sub = bus.subscribe<EvData>([&](const EvData& e) {
        total += static_cast<int>(e.payload.size());
    });
    std::vector<std::thread> publishers;
    for (int t = 0; t < 4; ++t)
    {
        publishers.emplace_back([&bus]() {
            for (int i = 0; i < 100; ++i)
            {
                bus.publish(EvData{"ab"});  // 每次 +2
            }
        });
    }
    for (auto& th : publishers) th.join();
    LSX_EXPECT_EQ(total.load(), 800);  // 4*100*2
}

LSX_TEST(EventBus, BusDestroyInvalidatesSubscriptions) {
    auto bus = std::make_unique<EventBus::EventBus>();
    std::atomic<int> n{0};
    auto sub = bus->subscribe<EvData>([&](const EvData&) { ++n; });
    LSX_EXPECT_TRUE(sub.isValid());
    bus.reset();  // 总线销毁
    LSX_EXPECT_TRUE(!sub.isValid());
    sub.unsubscribe();  // 对已销毁总线退订不崩溃
    LSX_EXPECT_TRUE(!sub.isValid() && n == 0);
}

LSX_TEST(EventBus, MutableSubscriberKeepsStateBetweenPublications) {
    EventBus::EventBus bus;
    std::vector<int> observations;
    auto handle = bus.subscribe<int>([&observations, count = 0](const int&) mutable {
        observations.push_back(++count);
    });
    bus.publish(0);
    bus.publish(0);
    LSX_EXPECT_EQ(observations, (std::vector<int>{1, 2}));
}

LSX_TEST(EventBus, UnsubscribeReleasesNestedSubscriptionOutsideLock) {
    EventBus::EventBus bus;
    auto inner = std::make_shared<EventBus::Subscription>(
        bus.subscribe<EvClick>([](const EvClick&) {}));
    auto outer = bus.subscribe<EvKey>([inner](const EvKey&) {});
    inner.reset();
    LSX_EXPECT_EQ(bus.subscriberCount<EvClick>(), 1u);
    outer.unsubscribe();
    LSX_EXPECT_EQ(bus.subscriberCount<EvClick>(), 0u);
    LSX_EXPECT_EQ(bus.subscriberCount<EvKey>(), 0u);
}

LSX_TEST(EventBus, SameHandleConcurrentCancellationAndCheck) {
    EventBus::EventBus bus;
    std::atomic<int> calls{0};
    EventBus::Subscription handle;
    handle = bus.subscribe<EvKey>([&](const EvKey&) {
        ++calls;
        handle.unsubscribe();
    });
    std::vector<std::thread> workers;
    for (int i=0; i<6; ++i) workers.emplace_back([&] {
        for (int j=0; j<50; ++j) {
            if (handle.isValid()) bus.publish(EvKey{1});
            handle.unsubscribe();
        }
    });
    for (auto& worker : workers) worker.join();
    LSX_EXPECT_TRUE(!handle.isValid());
    LSX_EXPECT_EQ(bus.subscriberCount<EvKey>(), 0u);
    LSX_EXPECT_TRUE(calls >= 1 && calls <= 6);
}

LSX_TEST(EventBus, SnapshotChecksCancellationAndDefersNewMembers) {
    EventBus::EventBus bus;
    EventBus::Subscription second, later;
    int oldCount = 0, newCount = 0;
    auto first = bus.subscribe<int>([&](int) {
        second.unsubscribe();
        if (!later.isValid()) later = bus.subscribe<int>([&](int) { ++newCount; });
    });
    second = bus.subscribe<int>([&](int) { ++oldCount; });
    bus.publish(1);
    LSX_EXPECT_EQ(oldCount, 0);
    LSX_EXPECT_EQ(newCount, 0);
    bus.publish(2);
    LSX_EXPECT_EQ(newCount, 1);
}

LSX_TEST(EventBus, EmptyRejectedAndThrowStopsOnlyCurrentPublication) {
    EventBus::EventBus bus;
    auto invalid = bus.subscribe<int>({});
    LSX_EXPECT_TRUE(!invalid.isValid());
    LSX_EXPECT_EQ(bus.subscriberCount<int>(), 0u);
    auto one = bus.subscribe<int>([](int v) { if (v == 1) throw 42; });
    int received = 0;
    auto two = bus.subscribe<int>([&](int v) { received += v; });
    bool thrown = false;
    try { bus.publish(1); } catch (int e) { thrown = e == 42; }
    LSX_EXPECT_TRUE(thrown);
    LSX_EXPECT_EQ(received, 0);
    bus.publish(2);
    LSX_EXPECT_EQ(received, 2);
}

LSX_TEST(EventBus, UnsubscribeDoesNotAwaitAlreadyEnteredHandler) {
    EventBus::EventBus bus;
    std::promise<void> entered, release;
    auto ready = entered.get_future();
    auto gate = release.get_future();
    auto owner = std::make_shared<int>(0);
    auto handle = bus.subscribe<int>([owner, &entered, &gate](int) {
        entered.set_value();
        gate.wait_for(std::chrono::seconds(3));
        ++*owner;
    });
    auto pending = std::async(std::launch::async, [&] { bus.publish(1); });
    const auto state = ready.wait_for(std::chrono::seconds(2));
    handle.unsubscribe();
    const auto in_progress = pending.wait_for(std::chrono::seconds(0));
    release.set_value();
    pending.get();
    LSX_EXPECT_EQ(state, std::future_status::ready);
    LSX_EXPECT_EQ(in_progress, std::future_status::timeout);
    LSX_EXPECT_EQ(*owner, 1);
}
