/**
 * @file test_gapfill.cpp
 * @brief 未覆盖类补测：Queue / LogFormatter / FileWriter / WinsockManager / BRAMMapper(logic) / CircularQueue Peek 回归
 */
#include "../tests/test_framework.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <thread>
#include <vector>

#include "Queue.h"
#include "CircularQueue.h"
#include "FIFO.h"
#include "LogFormatter.h"
#include "Logger.h"
#include "SharedMemory.h"
#include <fstream>
#include "example_temp_file.h"
#ifdef _WIN32
#include "DataTransfer/TcpServer.h"
#include "DataTransfer/TcpClient.h"
#include "DataTransfer/WinsockManager.h"
#endif

using namespace LSX_LIB;

LSX_TEST(QueueModule, PushPopOrder) {
    Memory::Queue<int> q;
    q.Push(1); q.Push(2); q.Push(3);
    auto v1 = q.Pop();
    LSX_EXPECT_TRUE(v1.has_value() && *v1 == 1);
    LSX_EXPECT_EQ(q.Size(), 2u);
    auto v2 = q.Pop();
    LSX_EXPECT_TRUE(v2.has_value() && *v2 == 2);
    q.Push(4);
    auto v3 = q.Pop();
    auto v4 = q.Pop();
    LSX_EXPECT_TRUE(v3.has_value() && *v3 == 3);
    LSX_EXPECT_TRUE(v4.has_value() && *v4 == 4);
    LSX_EXPECT_TRUE(q.IsEmpty());
    LSX_EXPECT_TRUE(!q.Pop().has_value());
}

LSX_TEST(QueueModule, PeekDoesNotRemove) {
    Memory::Queue<int> q;
    q.Push(99);
    LSX_EXPECT_EQ(q.Peek(), 99);
    LSX_EXPECT_EQ(q.Size(), 1u);
}

LSX_TEST(QueueModule, ConcurrentPushPop) {
    Memory::Queue<int> q;
    int count = 0;
    bool ordered = true;
    std::thread prod([&]() { for (int i = 0; i < 500; ++i) q.Push(i); });
    std::thread cons([&]() {
        const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (count < 500 && std::chrono::steady_clock::now() < until) {
            if (auto item = q.Pop()) {
                if (*item != count) ordered = false;
                ++count;
            } else std::this_thread::yield();
        }
    });
    prod.join(); cons.join();
    LSX_EXPECT_TRUE(ordered);
    LSX_EXPECT_EQ(count, 500);
    LSX_EXPECT_TRUE(q.IsEmpty());
}

LSX_TEST(QueueModule, CircularQueuePeekAfterV06Fix) {
    // v0.6.1 回归：Peek 持锁调 IsEmptyUnlocked（曾因重入死锁）；空队列返回 nullopt 不再抛异常
    Memory::CircularQueue<int> q(4);
    LSX_EXPECT_TRUE(!q.Peek().has_value());
    q.Enqueue(7);
    auto v = q.Peek();
    LSX_EXPECT_TRUE(v.has_value() && *v == 7);
    LSX_EXPECT_EQ(q.Size(), 1u);
    q.Enqueue(8); q.Enqueue(9);
    auto v2 = q.Peek();
    LSX_EXPECT_TRUE(v2.has_value() && *v2 == 7);
    LSX_EXPECT_EQ(q.Size(), 3u);
}

LSX_TEST(QueueModule, CircularQueuePeekConcurrentRegression) {
    // 并发 Enqueue/Dequeue/Peek 混跑——v0.1.2 Peek 死锁的并发回归
    Memory::CircularQueue<int> q(256);
    std::atomic<bool> stop{false};
    std::thread peeker([&]() {
        while (!stop.load()) { (void)q.Peek(); std::this_thread::sleep_for(std::chrono::microseconds(20)); }
    });
    for (int i = 0; i < 200; ++i) LSX_EXPECT_TRUE(q.Enqueue(i));
    int drained = 0;
    while (drained < 200) { if (q.Dequeue().has_value()) ++drained; else std::this_thread::sleep_for(std::chrono::microseconds(50)); }
    stop = true;
    peeker.join();
    LSX_EXPECT_EQ(drained, 200);
}

// ---------- LogFormatter ----------

LSX_TEST(LogFormatter, BasicFormatContainsParts) {
    Logger::LogFormatter fmt;
    std::string formatted = fmt.Format(
        Logger::LogLevel::INFO, "hello formatter", "test_file.cpp", 42, "testFunc");
    LSX_EXPECT_TRUE(formatted.find("INFO") != std::string::npos);
    LSX_EXPECT_TRUE(formatted.find("hello formatter") != std::string::npos);
    LSX_EXPECT_TRUE(formatted.find("test_file.cpp") != std::string::npos);
    LSX_EXPECT_TRUE(formatted.find("42") != std::string::npos);
}

// ---------- Logger 文件输出（FileWriter 路径） ----------

LSX_TEST(Logger, FileOutputCreatesAndWrites) {
    example::TemporaryFile file;
    const auto& path = file.path;
    Logger::LoggerConfig cfg;
    cfg.level = Logger::LogLevel::INFO;
    cfg.mode = Logger::OutputMode::File;
    cfg.filepath = path;
    {
        Logger::Logger logger(cfg);
        LSX_LOG_INFO(logger, "file output check");
    }
    std::ifstream f(path);
    std::string content((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    LSX_EXPECT_TRUE(content.find("file output check") != std::string::npos);
}

LSX_TEST(Logger, LevelChangeAtRuntime) {
    // 语义：初始 WARNING → WARNING/ERROR 可见；降到 ERROR 后仅 ERROR 可见
    Logger::LoggerConfig cfg;
    cfg.level = Logger::LogLevel::WARNING;
    cfg.mode = Logger::OutputMode::File;
    example::TemporaryFile file;
    cfg.filepath = file.path;
    {
        Logger::Logger logger(cfg);
        LSX_LOG_WARNING(logger, "before change warning");    // WARNING 级别下可见
        logger.SetLogLevel(Logger::LogLevel::ERROR);
        LSX_LOG_WARNING(logger, "after change warning");     // 降级后被过滤
        LSX_LOG_ERROR(logger, "after change error");         // 仍可见
    }
    std::ifstream f(file.path);
    std::string content((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    LSX_EXPECT_TRUE(content.find("before change warning") != std::string::npos);
    LSX_EXPECT_TRUE(content.find("after change error") != std::string::npos);
    LSX_EXPECT_TRUE(content.find("after change warning") == std::string::npos);
}

// ---------- SharedMemory 多进程语义补充 ----------

LSX_TEST(SharedMemory, WriteReadOffsets) {
    Memory::SharedMemory shm;
    example::TemporaryFile keyFile;
    const auto path = keyFile.sharedKey();
    LSX_EXPECT_TRUE(shm.Create(path, 128));
    LSX_EXPECT_EQ(shm.Write(10, std::vector<std::uint8_t>{1, 2, 3, 4}), 4u);
    LSX_EXPECT_EQ(shm.Write(60, std::vector<std::uint8_t>{9, 8, 7}), 3u);
    std::uint8_t a[4] = {}, b[3] = {};
    LSX_EXPECT_EQ(shm.Read(10, a, 4), 4u);
    LSX_EXPECT_EQ(shm.Read(60, b, 3), 3u);
    LSX_EXPECT_EQ(a[0], std::uint8_t(1));
    LSX_EXPECT_EQ(b[2], std::uint8_t(7));
    shm.Detach();
    LSX_EXPECT_TRUE(shm.Destroy());
}

#ifdef _WIN32
LSX_TEST(WinsockManager, CoreLibraryLoopback) {
    // No manual startup before the core library creates its first socket.
    DataTransfer::TcpServer server(0);
    LSX_EXPECT_TRUE(server.setReceiveTimeout(2000) && server.create() && server.port());
    {
        DataTransfer::WinsockManager extra;
        LSX_EXPECT_TRUE(extra.ready());
    }
    // Releasing a second manager must not stop the library's Winsock session.
    DataTransfer::TcpClient client("127.0.0.1", server.port());
    LSX_EXPECT_TRUE(client.create() && server.acceptConnection(2000));
    std::uint8_t b = 7;
    LSX_EXPECT_TRUE(client.send(&b, 1));
    b = 0;
    LSX_EXPECT_TRUE(server.receive(&b, 1) == 1 && b == 7);
}
#endif
