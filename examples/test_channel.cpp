#include "../tests/test_framework.h"
#include "Channel/lsx_channel.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <future>
#include <memory>
#include <numeric>
#include <stdexcept>
#include <vector>

using namespace std::chrono_literals;
using LSX_LIB::Channel::Channel;

namespace {

template <typename Result, typename Error>
void expectError(const Result& result, Error error)
{
    LSX_EXPECT_TRUE(result.isErr());
    LSX_EXPECT_EQ(result.error(), error);
}

struct CopyCanFail
{
    explicit CopyCanFail(int value) : value(value) {}
    CopyCanFail(const CopyCanFail&) { throw std::runtime_error("copy failed"); }
    CopyCanFail(CopyCanFail&&) noexcept = default;

    int value;
};

} // namespace

LSX_TEST(Channel, RejectsZeroCapacity)
{
    bool rejected = false;
    try {
        Channel<int> channel(0);
    } catch (const std::invalid_argument&) {
        rejected = true;
    }
    LSX_EXPECT_TRUE(rejected);
}

LSX_TEST(Channel, DrainsInOrderAfterClose)
{
    Channel<int> channel(2);
    LSX_EXPECT_TRUE(channel.send(10).isOk());
    LSX_EXPECT_TRUE(channel.trySend(20).isOk());
    channel.close();
    channel.close();
    expectError(channel.send(30), Channel<int>::Error::Closed);

    const auto first = channel.receive();
    const auto second = channel.tryReceive();
    LSX_EXPECT_TRUE(first.isOk() && second.isOk());
    LSX_EXPECT_EQ(first.value(), 10);
    LSX_EXPECT_EQ(second.value(), 20);
    expectError(channel.receive(), Channel<int>::Error::Closed);
}

LSX_TEST(Channel, FailedSendPreservesMoveOnlyMessage)
{
    using Messages = Channel<std::unique_ptr<int>>;
    Messages channel(1);
    expectError(channel.tryReceive(), Messages::Error::WouldBlock);
    auto first = std::make_unique<int>(10);
    LSX_EXPECT_TRUE(channel.trySend(std::move(first)).isOk());
    LSX_EXPECT_TRUE(!first);

    auto pending = std::make_unique<int>(20);
    expectError(channel.trySend(std::move(pending)), Messages::Error::WouldBlock);
    expectError(channel.sendUntil(Messages::Clock::now(), std::move(pending)),
                Messages::Error::Timeout);
    channel.close();
    expectError(channel.trySend(std::move(pending)), Messages::Error::Closed);
    LSX_EXPECT_TRUE(pending && *pending == 20);

    const auto received = channel.receive();
    LSX_EXPECT_TRUE(received.isOk());
    LSX_EXPECT_EQ(*received.value(), 10);
}

LSX_TEST(Channel, DeadlineAndReadyState)
{
    using Messages = Channel<int>;
    Messages channel(1);
    const auto deadline = Messages::Clock::now() + 20ms;
    expectError(channel.receiveUntil(deadline), Messages::Error::Timeout);
    LSX_EXPECT_TRUE(Messages::Clock::now() >= deadline);

    LSX_EXPECT_TRUE(channel.sendUntil(deadline, 42).isOk());
    const auto received = channel.receiveUntil(deadline);
    LSX_EXPECT_TRUE(received.isOk());
    LSX_EXPECT_EQ(received.value(), 42);
    channel.close();
    expectError(channel.receiveUntil(deadline), Messages::Error::Closed);
}

LSX_TEST(Channel, SendWakesReceiver)
{
    Channel<int> channel(1);
    std::promise<void> started;
    auto receiver = std::async(std::launch::async, [&] {
        started.set_value();
        return channel.receiveUntil(Channel<int>::Clock::now() + 5s);
    });
    started.get_future().wait();
    const auto waiting = receiver.wait_for(20ms);
    LSX_EXPECT_TRUE(channel.trySend(42).isOk());
    LSX_EXPECT_EQ(receiver.wait_for(1s), std::future_status::ready);
    const auto received = receiver.get();
    LSX_EXPECT_EQ(waiting, std::future_status::timeout);
    LSX_EXPECT_TRUE(received.isOk());
    LSX_EXPECT_EQ(received.value(), 42);
}

LSX_TEST(Channel, ReceiveWakesSender)
{
    Channel<int> channel(1);
    LSX_EXPECT_TRUE(channel.trySend(1).isOk());
    std::promise<void> started;
    auto sender = std::async(std::launch::async, [&] {
        started.set_value();
        return channel.sendUntil(Channel<int>::Clock::now() + 5s, 2);
    });
    started.get_future().wait();
    const auto waiting = sender.wait_for(20ms);
    const auto first = channel.tryReceive();
    LSX_EXPECT_EQ(sender.wait_for(1s), std::future_status::ready);
    const auto sent = sender.get();
    const auto second = channel.tryReceive();
    LSX_EXPECT_EQ(waiting, std::future_status::timeout);
    LSX_EXPECT_TRUE(sent.isOk() && first.isOk() && second.isOk());
    LSX_EXPECT_EQ(first.value(), 1);
    LSX_EXPECT_EQ(second.value(), 2);
}

LSX_TEST(Channel, CloseWakesAllWaiters)
{
    using Messages = Channel<int>;
    Messages full(1);
    Messages empty(1);
    LSX_EXPECT_TRUE(full.trySend(1).isOk());
    std::promise<void> started[4];
    auto send = [&](int i) { started[i].set_value(); return full.sendUntil(Messages::Clock::now() + 5s, 2); };
    auto receive = [&](int i) { started[i].set_value(); return empty.receiveUntil(Messages::Clock::now() + 5s); };
    auto first_sender = std::async(std::launch::async, send, 0);
    auto second_sender = std::async(std::launch::async, send, 1);
    auto first_receiver = std::async(std::launch::async, receive, 2);
    auto second_receiver = std::async(std::launch::async, receive, 3);
    for (auto& signal : started) signal.get_future().wait();
    const auto sender_waiting = first_sender.wait_for(20ms);
    const auto receiver_waiting = first_receiver.wait_for(20ms);

    full.close();
    empty.close();

    LSX_EXPECT_EQ(sender_waiting, std::future_status::timeout);
    LSX_EXPECT_EQ(receiver_waiting, std::future_status::timeout);
    LSX_EXPECT_EQ(first_sender.wait_for(1s), std::future_status::ready);
    LSX_EXPECT_EQ(second_sender.wait_for(1s), std::future_status::ready);
    LSX_EXPECT_EQ(first_receiver.wait_for(1s), std::future_status::ready);
    LSX_EXPECT_EQ(second_receiver.wait_for(1s), std::future_status::ready);
    expectError(first_sender.get(), Messages::Error::Closed);
    expectError(second_sender.get(), Messages::Error::Closed);
    expectError(first_receiver.get(), Messages::Error::Closed);
    expectError(second_receiver.get(), Messages::Error::Closed);
    const auto buffered = full.tryReceive();
    LSX_EXPECT_TRUE(buffered.isOk());
    LSX_EXPECT_EQ(buffered.value(), 1);
}

LSX_TEST(Channel, CloseReleasesBlockingCallsAndPreservesInput)
{
    using Messages = Channel<std::unique_ptr<int>>;
    Messages full(1), empty(1);
    LSX_EXPECT_TRUE(full.send(std::make_unique<int>(1)).isOk());
    auto pending = std::make_unique<int>(2);
    std::promise<void> sending, receiving;
    auto sender = std::async(std::launch::async, [&] { sending.set_value(); return full.send(std::move(pending)); });
    auto receiver = std::async(std::launch::async, [&] { receiving.set_value(); return empty.receive(); });
    sending.get_future().wait();
    receiving.get_future().wait();
    const auto sender_before = sender.wait_for(20ms);
    const auto receiver_before = receiver.wait_for(20ms);
    full.close();
    empty.close();
    LSX_EXPECT_EQ(sender_before, std::future_status::timeout);
    LSX_EXPECT_EQ(receiver_before, std::future_status::timeout);
    expectError(sender.get(), Messages::Error::Closed);
    expectError(receiver.get(), Messages::Error::Closed);
    LSX_EXPECT_TRUE(pending && *pending == 2);
    expectError(full.sendUntil(Messages::Clock::now(), std::move(pending)), Messages::Error::Closed);
    LSX_EXPECT_TRUE(pending && *pending == 2);
    const auto buffered = full.receiveUntil(Messages::Clock::now());
    LSX_EXPECT_TRUE(buffered.isOk() && buffered.value() && *buffered.value() == 1);
    expectError(full.tryReceive(), Messages::Error::Closed);
}

LSX_TEST(Channel, MultipleProducersAndConsumers)
{
    using Messages = Channel<int>;
    Messages channel(3);
    constexpr int producer_count = 4;
    constexpr int batch_size = 100;
    std::vector<std::future<std::vector<int>>> consumers;
    for (int i = 0; i < 3; ++i)
    {
        consumers.push_back(std::async(std::launch::async, [&] {
            std::vector<int> values;
            auto item = channel.receiveUntil(Messages::Clock::now() + 5s);
            while (item.isOk())
            {
                values.push_back(item.value());
                item = channel.receiveUntil(Messages::Clock::now() + 5s);
            }
            expectError(item, Messages::Error::Closed);
            return values;
        }));
    }

    std::vector<std::future<bool>> producers;
    for (int i = 0; i < producer_count; ++i)
    {
        producers.push_back(std::async(std::launch::async, [&, i] {
            for (int offset = 0; offset < batch_size; ++offset)
            {
                if (channel.sendUntil(Messages::Clock::now() + 5s, i * batch_size + offset).isErr())
                    return false;
            }
            return true;
        }));
    }
    bool all_sent = true;
    for (auto& producer : producers)
        all_sent = producer.get() && all_sent;
    channel.close();

    std::vector<int> received;
    for (auto& consumer : consumers)
    {
        const auto values = consumer.get();
        received.insert(received.end(), values.begin(), values.end());
    }
    std::sort(received.begin(), received.end());
    std::vector<int> expected(producer_count * batch_size);
    std::iota(expected.begin(), expected.end(), 0);
    LSX_EXPECT_TRUE(all_sent);
    LSX_EXPECT_EQ(received, expected);
}

LSX_TEST(Channel, FailedConstructionLeavesSpaceAvailable)
{
    Channel<CopyCanFail> channel(1);
    const CopyCanFail item(42);
    bool threw = false;
    try {
        (void)channel.trySend(item);
    } catch (const std::runtime_error&) {
        threw = true;
    }
    LSX_EXPECT_TRUE(threw);
    expectError(channel.tryReceive(), Channel<CopyCanFail>::Error::WouldBlock);
    LSX_EXPECT_TRUE(channel.trySend(42).isOk());
    const auto received = channel.tryReceive();
    LSX_EXPECT_TRUE(received.isOk());
    LSX_EXPECT_EQ(received.value().value, 42);
}

LSX_TEST(Channel, PerProducerOrderWithSingleReader)
{
    using Messages = Channel<int>;
    Messages q(1);
    constexpr int batch = 50;
    int expected[3] = {};
    std::vector<std::future<bool>> workers;
    for (int id = 0; id < 3; ++id) {
        workers.push_back(std::async(std::launch::async, [&, id] {
            for (int i = 0; i < batch; ++i)
                if (q.sendUntil(Messages::Clock::now() + 5s, id * batch + i).isErr())
                    return false;
            return true;
        }));
    }
    bool ordered = true;
    for (int i = 0; i < 3 * batch; ++i) {
        const auto item = q.receiveUntil(Messages::Clock::now() + 5s);
        if (item.isErr()) { ordered = false; break; }
        const int v = item.value();
        if (v < 0 || v >= 3 * batch || expected[v / batch]++ != v % batch)
            ordered = false;
    }
    q.close();
    for (auto& worker : workers) LSX_EXPECT_TRUE(worker.get());
    LSX_EXPECT_TRUE(ordered);
    for (int n : expected) LSX_EXPECT_EQ(n, batch);
}

LSX_TEST(Channel, FailedEnqueuePassesSpaceToAnotherSender)
{
    struct Attempt {
        explicit Attempt(int v) : value(v) {}
        explicit Attempt(std::atomic<int>& count) : value(42) {
            if (count.fetch_add(1) == 0) throw std::runtime_error("first attempt");
        }
        int value;
    };
    using Messages = Channel<Attempt>;
    Messages q(1);
    LSX_EXPECT_TRUE(q.send(1).isOk());
    std::atomic<int> count{0};
    std::promise<void> started[2];
    auto send = [&](int n) {
        started[n].set_value();
        try {
            return q.sendUntil(Messages::Clock::now() + 5s, count).isOk() ? 1 : 0;
        } catch (const std::runtime_error&) { return 2; }
    };
    auto first = std::async(std::launch::async, send, 0);
    auto second = std::async(std::launch::async, send, 1);
    for (auto& signal : started) signal.get_future().wait();
    LSX_EXPECT_EQ(first.wait_for(20ms), std::future_status::timeout);
    LSX_EXPECT_EQ(second.wait_for(20ms), std::future_status::timeout);
    LSX_EXPECT_TRUE(q.receive().isOk());
    LSX_EXPECT_EQ(first.wait_for(2s), std::future_status::ready);
    LSX_EXPECT_EQ(second.wait_for(2s), std::future_status::ready);
    LSX_EXPECT_EQ(first.get() + second.get(), 3);
    const auto item = q.tryReceive();
    LSX_EXPECT_TRUE(item.isOk() && item.value().value == 42);
}

LSX_TEST(Channel, ContendedDeadlineStillChecksReadiness)
{
    struct Gate { std::promise<void> locked, release; };
    struct Message {
        explicit Message(Gate& gate) {
            gate.locked.set_value();
            gate.release.get_future().wait_for(5s);
        }
    };
    using Messages = Channel<Message>;
    for (bool timed : {false, true}) {
        Messages q(1);
        Gate gate;
        auto producer = std::async(std::launch::async, [&] { return q.send(gate); });
        gate.locked.get_future().wait();
        std::promise<void> started;
        auto reader = std::async(std::launch::async, [&] {
            const auto past = Messages::Clock::now();
            started.set_value();
            return timed ? q.receiveUntil(past) : q.tryReceive();
        });
        started.get_future().wait();
        const auto pending = reader.wait_for(10ms);
        gate.release.set_value();
        LSX_EXPECT_TRUE(producer.get().isOk() && reader.get().isOk());
        LSX_EXPECT_EQ(pending, std::future_status::timeout);
    }
}

LSX_TEST(Channel, ReceiveMoveConstructsWithoutAssignmentOrExtraTags)
{
    struct Item {
        explicit Item(int& n) : count(&n) {}
        Item(Item&& other) noexcept : count(other.count) { ++*count; }
        Item& operator=(Item&&) = delete;
        int* count;
    };
    int moves = 0;
    Channel<Item> q(1);
    LSX_EXPECT_TRUE(q.send(moves).isOk());
    auto result = q.receive();
    LSX_EXPECT_TRUE(result.isOk());
    // 一次从队首移入结果，另允许未执行 NRVO 时的返回值移动。
    LSX_EXPECT_TRUE(moves >= 1 && moves <= 2);
}
