/**
 * @file test_config.cpp
 * @brief Config 模块测试：INIReader 解析/默认值/边界
 */
#include "test_framework.h"

#include <cmath>
#include <cstdio>
#include <fstream>
#include <memory>
#ifndef _WIN32
#include <cerrno>
#include <csignal>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>
#endif
#include "../examples/example_temp_file.h"
#include "Config/GpioConfig/GPIOReader.h"

#include "INIReader.h"

using namespace LSX_LIB;

static Config::INIReader readIni(const char* content) {
    example::TemporaryFile file;
    std::ofstream output(file.path);
    output << content;
    output.close();
    LSX_EXPECT_TRUE(output.good());
    return Config::INIReader(file.path);
}

LSX_TEST(INIReader, ParseBasicTypes) {
    auto ini = readIni(
        "[server]\n"
        "port = 8080\n"
        "host = 192.168.1.1\n"
        "rate = 0.5\n"
        "verbose = true\n"
        "[debug]\n"
        "enabled = on\n");
    LSX_EXPECT_TRUE(ini.ParseError() == 0);
    LSX_EXPECT_EQ(ini.GetInteger("server", "port", 0), 8080);
    LSX_EXPECT_EQ(ini.Get("server", "host", ""), std::string("192.168.1.1"));
    LSX_EXPECT_TRUE(std::fabs(ini.GetReal("server", "rate", 0.0) - 0.5) < 1e-9);
    LSX_EXPECT_EQ(ini.GetBoolean("server", "verbose", false), true);
    LSX_EXPECT_EQ(ini.GetBoolean("debug", "enabled", false), true);   // on 变体
}

LSX_TEST(INIReader, DefaultValuesOnMissing) {
    auto ini = readIni("[server]\nport=9000\n");
    LSX_EXPECT_EQ(ini.ParseError(), 0);
    LSX_EXPECT_EQ(ini.GetInteger("server", "not_exist", 9999), 9999);
    LSX_EXPECT_EQ(ini.Get("server", "not_exist", "fallback"), std::string("fallback"));
    LSX_EXPECT_EQ(ini.GetBoolean("server", "not_exist", true), true);
}

LSX_TEST(INIReader, SectionNameCaseInsensitive) {
    auto ini = readIni("[SERVER]\nport = 9090\n");
    LSX_EXPECT_EQ(ini.GetInteger("server", "port", 0), 9090);   // 常见约定：section 不区分大小写
}

LSX_TEST(INIReader, CommentsAndBlankLinesIgnored) {
    auto ini = readIni(
        "; 行注释\n"
        "# 井号注释\n"
        "\n"
        "[server]  \n"
        "port = 7000 ; 行尾注释\n");
    LSX_EXPECT_EQ(ini.GetInteger("server", "port", 0), 7000);
}

LSX_TEST(INIReader, NonexistentFileReportsError) {
    example::TemporaryFile file;
    Config::INIReader ini(file.path + "/none.ini");
    LSX_EXPECT_TRUE(ini.ParseError() < 0);   // 文件打开失败返回负数
}

LSX_TEST(INIReader, MissingValueWithEmptyDefault) {
    auto ini = readIni("[a]\nb = 1\n");
    LSX_EXPECT_EQ(ini.Get("a", "missing", ""), std::string(""));
    LSX_EXPECT_EQ(ini.GetInteger("a", "b", 0), 1);
}

LSX_TEST(INIReader, FileStreamBomSectionsAndContinuation) {
    const auto close = [](std::FILE* file) { std::fclose(file); };
    std::unique_ptr<std::FILE, decltype(close)> input(std::tmpfile(), close);
    LSX_EXPECT_TRUE(input != nullptr);
    const char* ini = "\xEF\xBB\xBF[adc]\nrate: 0.125\nlabel=first\n  second ; comment\n[debug]\non=yes\n";
    LSX_EXPECT_TRUE(std::fputs(ini, input.get()) >= 0);
    std::rewind(input.get());
    Config::INIReader reader(input.get());
    LSX_EXPECT_EQ(reader.ParseError(), 0);
    LSX_EXPECT_EQ(reader.Sections().size(), 2u);
    LSX_EXPECT_EQ(reader.Sections().count("adc"), 1u);
    LSX_EXPECT_EQ(reader.GetFloat("adc", "rate", 1), 0.125f);
    LSX_EXPECT_EQ(reader.Get("adc", "label", ""), "first\nsecond");
    LSX_EXPECT_TRUE(reader.GetBoolean("debug", "on", false));
}

LSX_TEST(INIReader, FirstMalformedLineReported) {
    auto ini = readIni("[main]\na=1\nmissing_separator\n[unfinished\n");
    LSX_EXPECT_EQ(ini.ParseError(), 3);
}

LSX_TEST(GPIOReader, MissingValueFileReportsError) {
    // 普通临时文件不可能包含名为 value 的子文件，无须接触设备。
    example::TemporaryFile file;
    Config::GPIOReader gpio(file.path);
    LSX_EXPECT_TRUE(gpio.hanError());
    LSX_EXPECT_TRUE(!gpio.readGPIOState());
    LSX_EXPECT_TRUE(!gpio.WriteGPIOState(true));
}

LSX_TEST(INIReader, LegacyNumericPrefixes) {
    // 旧接口按数值前缀解析，不能无提示改为 ConfigStore 的严格规则。
    auto ini = readIni("[s]\ncount=09\nport=8000ms\nrate=1.25s\nmissing=auto\n");
    LSX_EXPECT_EQ(ini.ParseError(), 0);
    LSX_EXPECT_EQ(ini.GetInteger("s", "count", -1), 0);
    LSX_EXPECT_EQ(ini.GetInteger("s", "port", -1), 8000);
    LSX_EXPECT_EQ(ini.GetReal("s", "rate", -1), 1.25);
    LSX_EXPECT_EQ(ini.GetFloat("s", "rate", -1), 1.25f);
    LSX_EXPECT_EQ(ini.GetInteger("s", "missing", -1), -1);
}

#ifndef _WIN32
LSX_TEST(GPIOReader, ReportsBufferedWriteFailure) {
    char dir[] = "/tmp/liblsx-test-gpio-XXXXXX";
    LSX_EXPECT_TRUE(::mkdtemp(dir) != nullptr);
    struct Cleanup {
        const char* dir;
        std::string path;
        ~Cleanup() { std::remove(path.c_str()); ::rmdir(dir); }
    } cleanup{dir, std::string(dir) + "/value"};
    std::ofstream(cleanup.path).put('0');
    Config::GPIOReader gpio(dir);
    LSX_EXPECT_TRUE(!gpio.hanError());
    LSX_EXPECT_TRUE(gpio.WriteGPIOState(true) && gpio.readGPIOState());

    // 仅在子进程限制自建普通文件的写入；不修改父进程限额或连接硬件。
    const auto pid = ::fork();
    LSX_EXPECT_TRUE(pid >= 0);
    if (pid == 0) {
        struct rlimit limit{};
        if (::getrlimit(RLIMIT_FSIZE, &limit) != 0 ||
            std::signal(SIGXFSZ, SIG_IGN) == SIG_ERR) ::_exit(77);
        limit.rlim_cur = 0;
        if (::setrlimit(RLIMIT_FSIZE, &limit) != 0) ::_exit(77);
        ::_exit(gpio.WriteGPIOState(false) ? 1 : 0);
    }
    int status = 0;
    pid_t waited;
    do { waited = ::waitpid(pid, &status, 0); } while (waited < 0 && errno == EINTR);
    LSX_EXPECT_EQ(waited, pid);
    LSX_EXPECT_TRUE(WIFEXITED(status));
    if (WEXITSTATUS(status) == 77) LSX_SKIP("无法设置子进程单文件写入上限");
    LSX_EXPECT_EQ(WEXITSTATUS(status), 0);
    LSX_EXPECT_EQ(std::ifstream(cleanup.path).peek(), std::char_traits<char>::eof());
}
#endif
