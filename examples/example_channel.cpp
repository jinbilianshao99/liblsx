#include "Channel/lsx_channel.h"
#include "example_check.h"

#include <chrono>
#include <exception>
#include <iostream>
#include <memory>
#include <thread>
#include <vector>

// 单槽通道：队满时调用者仍持有消息，可选择重试；关闭后先读完存量。
static void demo_backpressure()
{
    using Frames = LSX_LIB::Channel::Channel<std::unique_ptr<int>>;
    Frames queue(1);
    const auto empty = queue.tryReceive();
    example::check(empty.isErr() && empty.error() == Frames::Error::WouldBlock, "空队列立即返回");
    example::check(queue.send(std::make_unique<int>(7)).isOk(), "阻塞发送到空槽");
    auto pending = std::make_unique<int>(8);
    const auto full = queue.trySend(std::move(pending));
    example::check(full.isErr() && full.error() == Frames::Error::WouldBlock && pending,
                   "队满时保留消息所有权");
    const auto first = queue.tryReceive();
    example::check(first.isOk() && first.value() && *first.value() == 7, "立即接收");
    const auto timed = queue.receiveUntil(Frames::Clock::now());
    example::check(timed.isErr() && timed.error() == Frames::Error::Timeout, "到期仍为空");
    example::check(queue.trySend(std::move(pending)).isOk() && !pending, "空位出现后重试");
    queue.close();
    const auto last = queue.receive();
    example::check(last.isOk() && last.value() && *last.value() == 8, "关闭后排空");
    const auto done = queue.receive();
    example::check(done.isErr() && done.error() == Frames::Error::Closed, "排空后结束");
}

int main() try
{
    demo_backpressure();
    using namespace std::chrono_literals;
    using Frames = LSX_LIB::Channel::Channel<std::unique_ptr<int>>;
    Frames frames(2);

    std::vector<int> received;
    std::exception_ptr consumer_error;
    int status = 0;
    {
        std::thread consumer([&] {
            try {
                // 关闭前等待新消息，关闭后继续读完已有消息。
                for (auto frame = frames.receive(); frame.isOk(); frame = frames.receive()) {
                    received.push_back(*frame.value());
                    std::cout << "处理帧 " << *frame.value() << '\n';
                }
            } catch (...) {
                consumer_error = std::current_exception();
                frames.close(); // 让等待空位的生产者及时退出
            }
        });
        // 所有退出路径（包括构造帧、入队时抛异常）都先关闭再等待线程。
        struct CloseAndJoin {
            Frames& queue;
            std::thread& worker;
            ~CloseAndJoin() { queue.close(); worker.join(); }
        } cleanup{frames, consumer};

        for (int number = 1; number <= 5; ++number) {
            auto frame = std::make_unique<int>(number);
            // 截止时间限制等空位的时间，不限制抢锁和调度延迟。
            const auto sent = frames.sendUntil(Frames::Clock::now() + 1s, std::move(frame));
            if (sent.isErr()) {
                if (sent.error() == Frames::Error::Timeout)
                    std::cerr << "发送帧超时 " << number << '\n';
                else
                    std::cerr << "通道已关闭，停止发送\n";
                status = 1;
                break;
            }
        }
    } // 消费者已退出，才读取它写入的结果。
    if (consumer_error) std::rethrow_exception(consumer_error);
    if (status == 0 && received != std::vector<int>{1, 2, 3, 4, 5}) {
        std::cerr << "关闭后未按顺序读完全部消息\n";
        return 1;
    }
    return status;
}
catch (const std::exception& error)
{
    return example::fail(error);
}
