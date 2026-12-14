#include "LogFormatter.h"

#include <string_view>
#include <ctime>

namespace LSX_LIB {
namespace Logger {

// A source label may come from a different build host. It is not a local file path.
static std::string_view GetBaseFileName(const char* filepath) {
    if (!filepath) return "UnknownFile";
    const std::string_view label(filepath);
    const auto pos = label.find_last_of("/\\");
    return pos == std::string_view::npos ? label : label.substr(pos + 1);
}

std::string LogFormatter::Format(LogLevel level,
                                 const std::string& msg,
                                 const char* file,
                                 int line,
                                 const char* func) {
    // 1. 时间戳
    auto now_sys_clock = std::chrono::system_clock::now();
    auto now_time_t = std::chrono::system_clock::to_time_t(now_sys_clock);
    // 使用 std::localtime。注意：std::localtime 不是线程安全的，但在Logger的Log方法中，
    //整个格式化和写入过程会被互斥锁保护，因此在这里是安全的。
    // 如果需要极致性能且格式化在锁外进行，应使用平台特定的线程安全版本（如 localtime_s, localtime_r）。
    std::tm now_tm;
#ifdef _WIN32
    localtime_s(&now_tm, &now_time_t);
#else
    localtime_r(&now_time_t, &now_tm); // POSIX
#endif

    // 获取毫秒部分
    auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now_sys_clock.time_since_epoch()) % 1000;

    std::ostringstream oss;
    oss << "[" << std::put_time(&now_tm, "%Y-%m-%d %H:%M:%S") 
        << "." << std::setfill('0') << std::setw(3) << ms.count() << "]";

    // 2. 线程ID
    oss << "[Thread " << std::this_thread::get_id() << "]";

    // 3. 日志级别
    oss << "[" << LogLevelToString(level) << "]";

    // 4. 文件名、行号、函数名
    oss << "[" << GetBaseFileName(file) << ":" << line << " (" << (func ? func : "UnknownFunc") << ")] ";
    
    // 5. 日志消息
    oss << msg;

    return oss.str();
}

std::string LogFormatter::LogLevelToString(LogLevel level) {
    switch (level) {
        case LogLevel::DEBUG:   return "DEBUG";
        case LogLevel::INFO:    return " INFO"; // 保持长度一致性
        case LogLevel::WARNING: return " WARN";
        case LogLevel::ERROR:   return "ERROR";
        default:                return " UNKN";
    }
}

} // namespace Logger
} // namespace LSX_LIB