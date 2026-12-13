/**
 * @file test_logger.cpp
 * @brief Logger 模块深度测试：级别过滤 / 文件输出与轮转 / 并发写入
 */
#include "test_framework.h"
#include "../examples/example_temp_file.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <thread>
#include <vector>

#include "Logger.h"
#include "LogCommon.h"

using namespace LSX_LIB;
using namespace std::chrono_literals;

LSX_TEST(Logger, LevelFilteringEnforced) {
    example::TemporaryFile file;
    Logger::LoggerConfig cfg;
    cfg.level = Logger::LogLevel::WARNING;
    cfg.mode = Logger::OutputMode::File;
    cfg.filepath = file.path;
    {
        Logger::Logger logger(cfg);
        LSX_LOG_DEBUG(logger, "debug should be filtered");
        LSX_LOG_INFO(logger, "info should be filtered");
        LSX_LOG_WARNING(logger, "warning passes");
        LSX_LOG_ERROR(logger, "error passes");
    }  // 析构刷盘
    std::ifstream f(file.path);
    std::string content((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    LSX_EXPECT_TRUE(content.find("warning passes") != std::string::npos);
    LSX_EXPECT_TRUE(content.find("error passes") != std::string::npos);
    LSX_EXPECT_TRUE(content.find("debug should be filtered") == std::string::npos);
    LSX_EXPECT_TRUE(content.find("info should be filtered") == std::string::npos);
}

LSX_TEST(Logger, FileRotationRespectsMaxLines) {
    example::TemporaryFile file;
    Logger::LoggerConfig cfg;
    cfg.level = Logger::LogLevel::INFO;
    cfg.mode = Logger::OutputMode::File;
    cfg.filepath = file.path;
    cfg.maxLines = 10;
    {
        Logger::Logger logger(cfg);
        for (int i = 0; i < 25; ++i) {
            LSX_LOG_INFO(logger, "rotation line " + std::to_string(i));
        }
    }
    // 无缓冲余量：轮转后应按原始顺序恰好保留末尾 10 条。
    std::ifstream f(file.path);
    std::string line;
    for (int i = 15; i < 25; ++i) {
        LSX_EXPECT_TRUE(static_cast<bool>(std::getline(f, line)));
        LSX_EXPECT_TRUE(line.find("rotation line " + std::to_string(i)) != std::string::npos);
    }
    LSX_EXPECT_TRUE(!std::getline(f, line));
}

LSX_TEST(Logger, ConcurrentMultiThreadWrites) {
    example::TemporaryFile file;
    Logger::LoggerConfig cfg;
    cfg.level = Logger::LogLevel::INFO;
    cfg.mode = Logger::OutputMode::File;
    cfg.filepath = file.path;
    {
        Logger::Logger logger(cfg);
        std::vector<std::thread> threads;
        std::atomic<int> written{0};
        for (int t = 0; t < 4; ++t) {
            threads.emplace_back([&logger, &written, t]() {
                for (int i = 0; i < 50; ++i) {
                    LSX_LOG_INFO(logger, "thread " + std::to_string(t) + " line " + std::to_string(i));
                    ++written;
                }
            });
        }
        for (auto& th : threads) th.join();
        LSX_EXPECT_EQ(written.load(), 200);
    }
    std::ifstream f(file.path);
    int lines = 0;
    std::string line;
    while (std::getline(f, line)) ++lines;
    LSX_EXPECT_EQ(lines, 200);  // 并发写入不丢行
}

LSX_TEST(Logger, LogMessageContainsMetadata) {
    example::TemporaryFile file;
    Logger::LoggerConfig cfg;
    cfg.level = Logger::LogLevel::INFO;
    cfg.mode = Logger::OutputMode::File;
    cfg.filepath = file.path;
    {
        Logger::Logger logger(cfg);
        LSX_LOG_INFO(logger, "metadata check");
    }
    std::ifstream f(file.path);
    std::string content((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    // 格式应含时间戳、级别、源码位置
    LSX_EXPECT_TRUE(content.find("INFO") != std::string::npos);
    LSX_EXPECT_TRUE(content.find("test_logger.cpp") != std::string::npos);
    LSX_EXPECT_TRUE(content.find("metadata check") != std::string::npos);
}

LSX_TEST(Logger, SwitchModeAndFlushBeforeDestruction) {
    example::TemporaryFile file;
    Logger::LoggerConfig cfg(Logger::LogLevel::WARNING, Logger::OutputMode::Console, file.path, 4);
    Logger::Logger logger(cfg);
    logger.SetOutputMode(Logger::OutputMode::File);
    LSX_EXPECT_EQ(logger.GetOutputMode(), Logger::OutputMode::File);
    LSX_LOG_INFO(logger, "filtered");
    logger.SetLogLevel(Logger::LogLevel::DEBUG);
    LSX_EXPECT_EQ(logger.GetLogLevel(), Logger::LogLevel::DEBUG);
    logger.Log(Logger::LogLevel::DEBUG, "direct-call", "src/app.cpp", 42, "tick");
    logger.Flush();
    std::ifstream in(file.path);
    std::string line;
    LSX_EXPECT_TRUE(static_cast<bool>(std::getline(in, line)));
    LSX_EXPECT_TRUE(line.find("[DEBUG]") != std::string::npos);
    LSX_EXPECT_TRUE(line.find("app.cpp:42 (tick)") != std::string::npos);
    LSX_EXPECT_TRUE(line.find("direct-call") != std::string::npos);
    LSX_EXPECT_TRUE(!std::getline(in, line));
    logger.SetOutputMode(Logger::OutputMode::Console);
    LSX_EXPECT_EQ(logger.GetOutputMode(), Logger::OutputMode::Console);
}

LSX_TEST(Logger, FormatterAndOneLineFileWriter) {
    Logger::LogFormatter formatter;
    const auto text = formatter.Format(Logger::LogLevel::ERROR, "failure", nullptr, 7, nullptr);
    LSX_EXPECT_TRUE(text.find("[Thread ") != std::string::npos);
    LSX_EXPECT_TRUE(text.find("[ERROR]") != std::string::npos);
    LSX_EXPECT_TRUE(text.find("UnknownFile:7 (UnknownFunc)") != std::string::npos);
    example::TemporaryFile file;
    Logger::FileWriter writer(file.path, 1);
    Logger::LogWriter& sink = writer;
    sink.Write("superseded");
    sink.Write(text);
    sink.Flush();
    std::ifstream in(file.path);
    std::string line;
    LSX_EXPECT_TRUE(static_cast<bool>(std::getline(in, line)));
    LSX_EXPECT_EQ(line, text);
    LSX_EXPECT_TRUE(!std::getline(in, line));
}

static std::string readLog(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
}

LSX_TEST(Logger, SharedPathUsesOneWindowAcrossWriters) {
    example::TemporaryFile file;
    Logger::FileWriter a(file.path, 2), b(file.path, 2);
    a.Write("A1");
    a.Write("A2");
    b.Write("B1");
    a.Write("A3");
    LSX_EXPECT_EQ(readLog(file.path), std::string("B1\nA3\n"));
    Logger::FileWriter incompatible(file.path, 5);
    incompatible.Write("ignored");
    LSX_EXPECT_TRUE(incompatible.ErrorCount() > 0);
    LSX_EXPECT_EQ(a.ErrorCount(), 0u);
    LSX_EXPECT_EQ(readLog(file.path), std::string("B1\nA3\n"));
}

LSX_TEST(Logger, ReopenRestoresPhysicalLinesAndNormalizesEndings) {
    example::TemporaryFile file;
    { std::ofstream f(file.path); f << "old\nfirst\nsecond\nlast"; }
    {
        Logger::FileWriter writer(file.path, 3);
        LSX_EXPECT_EQ(readLog(file.path), std::string("first\nsecond\nlast\n"));
        writer.Write("A\r\nB\n");
        LSX_EXPECT_EQ(readLog(file.path), std::string("last\nA\nB\n"));
    }
    Logger::FileWriter again(file.path, 3);
    again.Write("C\r\n");
    LSX_EXPECT_EQ(readLog(file.path), std::string("A\nB\nC\n"));
    LSX_EXPECT_EQ(again.ErrorCount(), 0u);
}

LSX_TEST(Logger, FailedOpenIsObservable) {
    example::TemporaryFile file;
    Logger::Logger logger({Logger::LogLevel::INFO, Logger::OutputMode::File, file.path + "/bad", 5});
    LSX_LOG_INFO(logger, "not written");
    logger.Flush();
    LSX_EXPECT_TRUE(logger.FileErrorCount() > 0);
    LSX_EXPECT_EQ(readLog(file.path), std::string{});
}

LSX_TEST(Logger, ModeSwitchRetainsMostRecentWindow) {
    example::TemporaryFile file;
    Logger::LoggerConfig cfg(Logger::LogLevel::INFO, Logger::OutputMode::File, file.path, 2);
    Logger::Logger logger(cfg);
    LSX_LOG_INFO(logger, "entry1");
    LSX_LOG_INFO(logger, "entry2");
    logger.SetOutputMode(Logger::OutputMode::Console);
    logger.SetOutputMode(Logger::OutputMode::File);
    LSX_LOG_INFO(logger, "entry3");
    const auto text = readLog(file.path);
    LSX_EXPECT_TRUE(text.find("entry1") == std::string::npos);
    LSX_EXPECT_TRUE(text.find("entry2") < text.find("entry3"));
    LSX_EXPECT_TRUE(text.find("entry3") != std::string::npos);
    LSX_EXPECT_EQ(logger.FileErrorCount(), 0u);
}

#ifndef _WIN32
LSX_TEST(Logger, RolloverFailurePreservesSnapshotAndCanRecover) {
    char root[] = "/tmp/liblsx-rollover-XXXXXX";
    LSX_EXPECT_TRUE(::mkdtemp(root) != nullptr);
    const std::string folder(root);
    const auto path = folder + "/app.log";
    const auto moved = folder + "-backup";
    Logger::FileWriter sink(path, 1);
    sink.Write("keep");
    // Isolate an ordinary I/O failure: the output directory is temporarily unavailable.
    LSX_EXPECT_EQ(std::rename(folder.c_str(), moved.c_str()), 0);
    sink.Write("not committed");
    const auto failures = sink.ErrorCount();
    const auto retained = readLog(moved + "/app.log");
    LSX_EXPECT_EQ(std::rename(moved.c_str(), folder.c_str()), 0);
    sink.Write("recovered");
    const auto final = readLog(path);
    std::remove(path.c_str());
    ::rmdir(folder.c_str());
    LSX_EXPECT_EQ(failures, 1u);
    LSX_EXPECT_EQ(retained, std::string("keep\n"));
    LSX_EXPECT_EQ(sink.ErrorCount(), failures);
    LSX_EXPECT_EQ(final, std::string("recovered\n"));
}
#endif
