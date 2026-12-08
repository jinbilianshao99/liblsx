#include "Channel/lsx_channel.h"

#include <chrono>
#include <iostream>
#include <memory>
#include <thread>

int main()
{
    using namespace std::chrono_literals;
    using Frames = LSX_LIB::Channel::Channel<std::unique_ptr<int>>;
    Frames frames(2);

    std::thread consumer([&] {
        // 关闭前等待新消息，关闭后继续读完已有消息。
        for (auto frame = frames.receive(); frame.isOk(); frame = frames.receive())
            std::cout << "处理帧 " << *frame.value() << '\n';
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
    return status;
}
