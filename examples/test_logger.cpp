/**
 * @file test_logger.cpp
 * @brief Logger 模块深度测试：级别过滤 / 文件输出与轮转 / 并发写入
 */
#include "../tests/test_framework.h"
#include "example_temp_file.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <thread>
#include <vector>

#ifndef _WIN32
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#include "Logger.h"
#include "LogCommon.h"
#include "AsyncLogWriter.h"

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

LSX_TEST(Logger, SourceLabelsStripBothKindsOfSeparators) {
    Logger::LogFormatter formatter;
    for (const auto* file : {"app.cpp", "src/app.cpp", R"(build\src\app.cpp)",
                             R"(build/src\app.cpp)", R"(build\src/app.cpp)"}) {
        const auto text = formatter.Format(Logger::LogLevel::INFO, "ok", file, 101, "entry");
        LSX_EXPECT_TRUE(text.find("[app.cpp:101 (entry)]") != std::string::npos);
    }
    const auto text = formatter.Format(Logger::LogLevel::INFO, "ok", nullptr, 101, nullptr);
    LSX_EXPECT_TRUE(text.find("[UnknownFile:101 (UnknownFunc)]") != std::string::npos);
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

LSX_TEST(Logger, ReconfigureSameFileAndKeepWorkingWriterOnConflict) {
    example::TemporaryFile file;
    Logger::Logger logger({Logger::LogLevel::INFO, Logger::OutputMode::File, file.path, 10});
    LSX_LOG_INFO(logger, "first");
    logger.SetFilePath(file.path, 2);
    LSX_LOG_INFO(logger, "second");
    LSX_LOG_INFO(logger, "third");
    LSX_EXPECT_EQ(logger.FileErrorCount(), 0u);
    LSX_EXPECT_TRUE(readLog(file.path).find("first") == std::string::npos);
    LSX_EXPECT_TRUE(readLog(file.path).find("second") != std::string::npos);
    {
        Logger::FileWriter shared(file.path, 2);
        logger.SetFilePath(file.path, 5);
        LSX_EXPECT_TRUE(logger.FileErrorCount() > 0);
        LSX_LOG_INFO(logger, "still writing");
        LSX_EXPECT_TRUE(readLog(file.path).find("still writing") != std::string::npos);
    }
    logger.SetFilePath(file.path, 5);
    LSX_LOG_INFO(logger, "fourth");
    LSX_EXPECT_TRUE(readLog(file.path).find("third") != std::string::npos);
    LSX_EXPECT_TRUE(readLog(file.path).find("fourth") != std::string::npos);
}

LSX_TEST(Logger, FailedRotationPreservesOriginalAndRetries) {
    example::TemporaryFile file;
    const std::string backup = file.path + ".1";
    Logger::RotatingFileWriter writer(file.path, 0, 1, 1);
    writer.Write("first");
#ifdef _WIN32
    LSX_EXPECT_TRUE(::CreateDirectoryA(backup.c_str(), nullptr) != 0);
#else
    LSX_EXPECT_EQ(::mkdir(backup.c_str(), 0700), 0);
#endif
    writer.Write("second");
    writer.Flush();
#ifdef _WIN32
    LSX_EXPECT_TRUE(::RemoveDirectoryA(backup.c_str()) != 0);
#else
    LSX_EXPECT_EQ(::rmdir(backup.c_str()), 0);
#endif
    LSX_EXPECT_TRUE(writer.ErrorCount() > 0);
    LSX_EXPECT_EQ(readLog(file.path), std::string("first\n"));
    writer.Write("third");
    writer.Flush();
    const auto saved = readLog(backup);
    std::remove(backup.c_str());
    LSX_EXPECT_EQ(saved, std::string("first\n"));
    LSX_EXPECT_EQ(readLog(file.path), std::string("third\n"));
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
    { std::ofstream f(file.path, std::ios::binary); f << "old\nfirst\nsecond\nlast"; }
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
namespace {
struct LogTestDirectory {
    char path[40] = "/tmp/liblsx-log-XXXXXX";
    LogTestDirectory() { LSX_EXPECT_TRUE(::mkdtemp(path) != nullptr); }
    ~LogTestDirectory() { if (path[0]) ::rmdir(path); }
    LogTestDirectory(const LogTestDirectory&) = delete;
    LogTestDirectory& operator=(const LogTestDirectory&) = delete;
};

// The runner calls tests sequentially. Restore the process cwd even on failed assertions.
struct RestoreWorkingDirectory {
    const int saved = ::open(".", O_RDONLY | O_DIRECTORY);
    RestoreWorkingDirectory() { LSX_EXPECT_TRUE(saved >= 0); }
    ~RestoreWorkingDirectory() {
        if (::fchdir(saved) != 0) std::terminate();
        ::close(saved);
    }
    RestoreWorkingDirectory(const RestoreWorkingDirectory&) = delete;
    RestoreWorkingDirectory& operator=(const RestoreWorkingDirectory&) = delete;
};
} // namespace

LSX_TEST(Logger, RotationAtDirectoryNameLimit) {
    LogTestDirectory dir;
    const long limit = ::pathconf(dir.path, _PC_NAME_MAX);
    if (limit < 14 || limit > 65536) LSX_SKIP("No finite, practical filename limit");
    const auto n = static_cast<std::size_t>(limit);
    const std::string utf8 = "\xe6\x97\xa5\xe5\xbf\x97"; // 日志
    for (const auto& name : {std::string(n - 11, 'a'), std::string(n - 10, 'b'),
                             std::string(n, 'c'), utf8 + std::string(n - utf8.size(), 'd')}) {
        const auto path = std::string(dir.path) + "/" + name;
        Logger::FileWriter writer(path, 2);
        for (const auto* line : {"x", "y", "z", "w"}) writer.Write(line);
        const auto contents = readLog(path);
        LSX_EXPECT_EQ(std::remove(path.c_str()), 0);
        LSX_EXPECT_EQ(writer.ErrorCount(), 0u);
        LSX_EXPECT_EQ(contents, std::string("z\nw\n"));
    }
    // The destination was removed, so a leaked temporary file would prevent rmdir.
    LSX_EXPECT_EQ(::rmdir(dir.path), 0);
    dir.path[0] = 0;
}

LSX_TEST(Logger, RotationPreservesPosixPermissions) {
    LogTestDirectory dir;
    const auto path = std::string(dir.path) + "/perm.log";
    {
        std::ofstream init(path, std::ios::binary);
        init << "seed\n";
    }
    LSX_EXPECT_EQ(::chmod(path.c_str(), 0644), 0);
    Logger::FileWriter writer(path, 2);
    for (const auto* line : {"a", "b", "c", "d", "e"}) writer.Write(line);
    struct stat st{};
    const int rc = ::lstat(path.c_str(), &st);
    const auto contents = readLog(path);
    std::remove(path.c_str());
    LSX_EXPECT_EQ(rc, 0);
    LSX_EXPECT_EQ(st.st_mode & 0777, 0644);
    LSX_EXPECT_EQ(writer.ErrorCount(), 0u);
    LSX_EXPECT_EQ(contents, std::string("d\ne\n"));
}

LSX_TEST(Logger, FileModePinsFirstResolvedRelativePath) {
    LogTestDirectory a, b;
    RestoreWorkingDirectory restore;
    const auto first = std::string(a.path) + "/daily.log";
    const auto second = std::string(b.path) + "/daily.log";
    for (const auto initial : {Logger::OutputMode::File, Logger::OutputMode::Console}) {
        LSX_EXPECT_EQ(::chdir(initial == Logger::OutputMode::File ? a.path : b.path), 0);
        Logger::Logger logger({Logger::LogLevel::INFO, initial, "daily.log", 3});
        LSX_EXPECT_EQ(::chdir(a.path), 0);
        logger.SetOutputMode(Logger::OutputMode::File);
        LSX_LOG_INFO(logger, "entry1");
        LSX_EXPECT_EQ(::chdir(b.path), 0);
        LSX_LOG_INFO(logger, "entry2");
        logger.SetOutputMode(Logger::OutputMode::Console);
        logger.SetOutputMode(Logger::OutputMode::File);
        LSX_LOG_INFO(logger, "entry3");
        const auto text = readLog(first);
        const bool other = ::access(second.c_str(), F_OK) == 0;
        std::remove(first.c_str());
        if (other) std::remove(second.c_str());
        LSX_EXPECT_EQ(logger.FileErrorCount(), 0u);
        LSX_EXPECT_TRUE(!other);
        LSX_EXPECT_TRUE(text.find("entry1") < text.find("entry2"));
        LSX_EXPECT_TRUE(text.find("entry2") < text.find("entry3"));
        LSX_EXPECT_TRUE(text.find("entry3") != std::string::npos);
    }
}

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

LSX_TEST(Logger, RotatingFileWriterRollsAndPrunes) {
    example::TemporaryFile file;
    const std::string p1 = file.path + ".1";
    const std::string p2 = file.path + ".2";
    const std::string p3 = file.path + ".3";
    std::remove(p1.c_str());
    std::remove(p2.c_str());
    std::remove(p3.c_str());
    {
        Logger::RotatingFileWriter writer(file.path, 30, 2, 0);
        for (int i = 0; i < 8; ++i) {
            writer.Write("line-" + std::to_string(i) + "-abcdefghij");
        }
        writer.Flush();
        LSX_EXPECT_EQ(writer.ErrorCount(), 0u);
    }
    const auto cur = readLog(file.path);
    const auto b1 = readLog(p1);
    const auto b2 = readLog(p2);
    const bool b3Exists = std::ifstream(p3).good();
    std::remove(p1.c_str());
    std::remove(p2.c_str());
    std::remove(p3.c_str());
    LSX_EXPECT_TRUE(!cur.empty());
    LSX_EXPECT_TRUE(!b1.empty());
    LSX_EXPECT_TRUE(!b2.empty());
    LSX_EXPECT_TRUE(!b3Exists);
}

LSX_TEST(Logger, AsyncLogWriterFlushBarrierAndDropPolicy) {
    struct CountingWriter : Logger::LogWriter {
        std::atomic<int> writes{0};
        std::atomic<int> flushes{0};
        void Write(const std::string&) override { ++writes; }
        void Flush() override { ++flushes; }
    };
    auto raw = std::make_unique<CountingWriter>();
    auto* observer = raw.get();
    {
        Logger::AsyncLogWriter async(std::move(raw), 64, Logger::AsyncLogWriter::OverflowPolicy::Block);
        for (int i = 0; i < 50; ++i) async.Write("msg");
        async.Flush();
        LSX_EXPECT_EQ(observer->writes.load(), 50);
        LSX_EXPECT_TRUE(observer->flushes.load() >= 1);
    }
    // Custom writer integration + ShouldLog short-circuit
    example::TemporaryFile file;
    Logger::Logger logger({Logger::LogLevel::WARNING, Logger::OutputMode::Console, file.path, 10});
    int evalCount = 0;
    auto expensive = [&]() { ++evalCount; return std::string("debug"); };
    LSX_LOG_DEBUG(logger, expensive());
    LSX_LOG_INFO(logger, expensive());
    LSX_EXPECT_EQ(evalCount, 0);
    auto sink = std::make_unique<Logger::RotatingFileWriter>(file.path, 1024, 2, 0);
    logger.SetCustomWriter(std::make_unique<Logger::AsyncLogWriter>(std::move(sink), 16));
    LSX_LOG_ERROR(logger, expensive());
    logger.Flush();
    LSX_EXPECT_EQ(evalCount, 1);
    LSX_EXPECT_TRUE(readLog(file.path).find("debug") != std::string::npos);
}

LSX_TEST(Logger, ConsoleWriterConcurrentSmoke) {
    Logger::ConsoleWriter cw;
    std::vector<std::thread> threads;
    for (int t = 0; t < 4; ++t) {
        threads.emplace_back([&cw, t] {
            for (int i = 0; i < 5; ++i) {
                cw.Write("[smoke] t=" + std::to_string(t) + " i=" + std::to_string(i));
            }
        });
    }
    for (auto& th : threads) th.join();
    LSX_EXPECT_TRUE(true);
}
