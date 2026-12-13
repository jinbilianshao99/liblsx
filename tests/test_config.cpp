/**
 * @file test_config.cpp
 * @brief Config 模块测试：INIReader 解析/默认值/边界
 */
#include "test_framework.h"

#include <cmath>
#include <cstdio>
#include <fstream>
#include <memory>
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
