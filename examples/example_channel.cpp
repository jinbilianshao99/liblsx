#include "Channel/lsx_channel.h"

#include <chrono>
#include <iostream>
#include <memory>
#include <thread>
#include <vector>

int main()
{
    using namespace std::chrono_literals;
    using Frames = LSX_LIB::Channel::Channel<std::unique_ptr<int>>;
    Frames frames(2);

    std::vector<int> received;
    std::thread consumer([&] {
        // 关闭前等待新消息，关闭后继续读完已有消息。
        for (auto frame = frames.receive(); frame.isOk(); frame = frames.receive()) {
            received.push_back(*frame.value());
            std::cout << "处理帧 " << *frame.value() << '\n';
        }
    });

    int status = 0;
    for (int number = 1; number <= 5; ++number)
    {
        auto frame = std::make_unique<int>(number);
        // 消费者处理不过来时，生产者最多等待到指定截止时间。
        if (frames.sendUntil(Frames::Clock::now() + 1s, std::move(frame)).isErr())
        {
            std::cerr << "发送帧超时 " << *frame << '\n';
            status = 1;
            break;
        }
    }

    frames.close();
    consumer.join();
    if (status == 0 && received != std::vector<int>{1, 2, 3, 4, 5}) {
        std::cerr << "关闭后未按顺序读完全部消息\n";
        return 1;
    }
    return status;
}
