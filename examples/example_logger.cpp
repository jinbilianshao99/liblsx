/**
 * @file example_logger.cpp
 * @brief LIBLSX Logger 模块使用示例
 *
 * 演示内容：
 *   1. 级别过滤（DEBUG/INFO/WARNING/ERROR）
 *   2. 控制台输出 与 文件输出切换
 *   3. 文件日志按最大行数轮转
 *   4. 日志宏的便捷用法
 *
 * 关键点：
 *   - 日志级别低于当前级别会被过滤掉，动态可调（SetLogLevel）。
 *   - 文件模式需提供 filepath；maxLines 控制文件最多保留的行数。
 *   - 宏 LSX_LOG_DEBUG/INFO/WARNING/ERROR 自动带上文件名、行号、函数名。
 */

#include "example_temp_file.h"

#include "Logger/Logger.h"

#include <fstream>
#include <iostream>
#include <vector>
#include <string>

namespace lg = LSX_LIB::Logger;

int main() try
{
    std::cout << "===== Logger 日志系统示例 =====\n";

    // ---- 1) 控制台输出，级别 DEBUG ----
    lg::LoggerConfig cfg;
    cfg.level = lg::LogLevel::DEBUG;
    cfg.mode = lg::OutputMode::Console;
    lg::Logger logger(cfg);

    // 宏形式：自动记录代码位置（文件:行号 函数名）
    LSX_LOG_DEBUG(logger, "这是一条调试信息");
    LSX_LOG_INFO(logger, "应用程序启动");
    LSX_LOG_WARNING(logger, "发现潜在问题");
    LSX_LOG_ERROR(logger, "发生严重错误");

    // ---- 2) 动态调级别：DEBUG 被过滤 ----
    logger.SetLogLevel(lg::LogLevel::WARNING);
    LSX_LOG_DEBUG(logger, "这条 DEBUG 不会输出");
    LSX_LOG_INFO(logger, "这条 INFO 也不会输出");
    LSX_LOG_WARNING(logger, "这条 WARNING 会输出");

    // ---- 3) 切到文件输出，最大 3 行轮转 ----
    logger.SetLogLevel(lg::LogLevel::DEBUG);
    example::TemporaryFile file;
    cfg.filepath = file.path;
    cfg.maxLines = 3;
    lg::Logger file_logger(cfg);      // 用带文件路径的配置重建
    file_logger.SetOutputMode(lg::OutputMode::File);

    for (int i = 1; i <= 5; ++i) {
        LSX_LOG_INFO(file_logger, "第 " + std::to_string(i) + " 条日志");
    }
    file_logger.SetLogLevel(lg::LogLevel::WARNING);
    LSX_LOG_DEBUG(file_logger, "被过滤的消息");
    file_logger.Flush();              // 读取文件验证前先刷新
    example::check(file_logger.FileErrorCount() == 0, "文件已成功写入并关闭");
    std::ifstream input(file.path);
    std::vector<std::string> lines;
    for (std::string line; std::getline(input, line); )
        lines.push_back(line);
    example::check(file_logger.GetOutputMode() == lg::OutputMode::File &&
                   file_logger.GetLogLevel() == lg::LogLevel::WARNING, "切换输出方式和级别");
    example::check(lines.size() == 3 && lines.front().find("第 3 条") != std::string::npos &&
                   lines.back().find("第 5 条") != std::string::npos, "保留最近三条日志并过滤 DEBUG");
    // 独立使用格式化器和输出器，验证源位置与实际写入的内容。
    file_logger.SetOutputMode(lg::OutputMode::Console);
    example::check(file_logger.GetOutputMode() == lg::OutputMode::Console, "切回控制台");
    lg::LogFormatter formatter;
    const auto text = formatter.Format(lg::LogLevel::INFO, "ready", "src/app.cpp", 42, "init");
    example::check(text.find("app.cpp:42") != std::string::npos &&
                   text.find("init") != std::string::npos, "格式化代码位置");
    lg::ConsoleWriter console;
    console.Write(text);
    console.Flush();
    example::TemporaryFile raw;
    lg::FileWriter writer(raw.path, 1);
    writer.Write("old");
    writer.Write(text);
    writer.Flush();
    std::ifstream fileInput(raw.path);
    std::string first;
    example::check(std::getline(fileInput, first) && first == text && !std::getline(fileInput, first),
                   "独立输出器只保留最后一行");
    std::cout << "文件轮转与级别过滤验证通过\n";
    return 0;
}
catch (const std::exception& error)
{
    return example::fail(error);
}
