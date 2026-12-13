// 保存订阅句柄，回调才会在后续 publish 中运行。
#include "example_check.h"
#include "EventBus/lsx_eventbus.h"

#include <vector>
#include <atomic>
#include <future>

namespace eb = LSX_LIB::EventBus;

struct SensorData { int value; };
struct ReadingRequested {};

int main() try
{
    eb::EventBus bus;
    std::vector<int> readings;
    auto sensor = bus.subscribe<SensorData>([&](const SensorData& event) {
        readings.push_back(event.value);
    });

    // 发布 ReadingRequested 后，回调同步转发 SensorData。
    auto bridge = bus.subscribe<ReadingRequested>([&](const ReadingRequested&) {
        bus.publish(SensorData{42});
    });
    example::check(sensor.isValid() && bridge.isValid(), "订阅句柄有效");

    int once_count = 0;
    eb::Subscription once;
    once = bus.subscribe<SensorData>([&](const SensorData&) {
        ++once_count;
        once.unsubscribe(); // 调用发生在回调快照的分发过程中。
    });

    int scoped_count = 0;
    {
        auto scoped = bus.subscribe<SensorData>([&](const SensorData&) { ++scoped_count; });
        example::check(bus.subscriberCount<SensorData>() == 3, "三个传感器订阅");
        bus.publish(ReadingRequested{});
    } // scoped 析构自动退订。
    bus.publish(SensorData{43});

    example::check(readings == std::vector<int>{42, 43}, "同步发布及嵌套转发");
    example::check(once_count == 1 && !once.isValid() && scoped_count == 1, "自退订和 RAII 退订");
    sensor.unsubscribe();
    bridge.unsubscribe();
    example::check(bus.subscriberCount<SensorData>() == 0, "所有传感器形式的订阅均已解除");
    // 多个发布线程可同时进入同一回调；共享计数必须同步。
    std::atomic<int> sum{0};
    auto concurrent = bus.subscribe<SensorData>([&](const SensorData& e) { sum += e.value; });
    auto publish = std::async(std::launch::async, [&] { bus.publish(SensorData{3}); });
    bus.publish(SensorData{4});
    publish.get();
    auto copy = concurrent; // 两个句柄指向同一订阅，任一退订都会使其他副本失效
    auto moved = std::move(copy);
    moved.unsubscribe();
    example::check(sum == 7 && !copy.isValid() && !concurrent.isValid(), "并发发布与句柄共享退订");

    // 解除外层订阅会释放其捕获对象，并在锁外触发内层订阅的自动退订。
    auto inner = std::make_shared<eb::Subscription>(
        bus.subscribe<SensorData>([](const SensorData&) {}));
    auto outer = bus.subscribe<ReadingRequested>([inner](const ReadingRequested&) {});
    inner.reset();
    outer.unsubscribe();
    example::check(bus.subscriberCount<SensorData>() == 0, "嵌套订阅释放");
    // 分发快照中的待调用项仍会检查取消标志。
    int hits = 0;
    eb::Subscription pending;
    auto cancel = bus.subscribe<ReadingRequested>([&](const ReadingRequested&) {
        pending.unsubscribe();
    });
    pending = bus.subscribe<ReadingRequested>([&](const ReadingRequested&) { ++hits; });
    bus.publish(ReadingRequested{});
    example::check(!pending.isValid() && hits == 0, "同批退订后跳过尚未执行的回调");
    std::cout << "EventBus 发布、转发、计数与退订验证通过\n";
    return 0;
}
catch (const std::exception& error)
{
    return example::fail(error);
}
