#include "test_framework.h"
#include "Channel/lsx_channel.h"

#include <algorithm>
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
    auto receiver = std::async(std::launch::async, [&] {
        return channel.receiveUntil(Channel<int>::Clock::now() + 5s);
    });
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
    auto sender = std::async(std::launch::async, [&] {
        return channel.sendUntil(Channel<int>::Clock::now() + 5s, 2);
    });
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
    auto send = [&] { return full.sendUntil(Messages::Clock::now() + 5s, 2); };
    auto receive = [&] { return empty.receiveUntil(Messages::Clock::now() + 5s); };
    auto first_sender = std::async(std::launch::async, send);
    auto second_sender = std::async(std::launch::async, send);
    auto first_receiver = std::async(std::launch::async, receive);
    auto second_receiver = std::async(std::launch::async, receive);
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
