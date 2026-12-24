#include "LogFormatter.h"

#include <cstdio>
#include <ctime>
#include <sstream>
#include <string_view>

namespace LSX_LIB {
namespace Logger {

// A source label may come from a different build host. It is not a local file path.
static std::string_view GetBaseFileName(const char* filepath) {
    if (!filepath) return "UnknownFile";
    const std::string_view label(filepath);
    const auto pos = label.find_last_of("/\\");
    return pos == std::string_view::npos ? label : label.substr(pos + 1);
}

static bool safeLocalTime(std::time_t t, std::tm& out) noexcept {
    out = {};
#ifdef _WIN32
    if (localtime_s(&out, &t) == 0) return true;
    out = {};
    return gmtime_s(&out, &t) == 0;
#else
    if (localtime_r(&t, &out) != nullptr) return true;
    out = {};
    return gmtime_r(&t, &out) != nullptr;
#endif
}

std::string LogFormatter::Format(LogLevel level,
                                 const std::string& msg,
                                 const char* file,
                                 int line,
                                 const char* func) {
    // 1. 时间戳：使用 floor<seconds> 确保秒和毫秒在同一边界下保持一致（避免 1970 前负数毫秒）
    const auto now_sys_clock = std::chrono::system_clock::now();
    const auto secs = std::chrono::floor<std::chrono::seconds>(now_sys_clock);
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now_sys_clock - secs).count();
    const auto now_time_t = std::chrono::system_clock::to_time_t(secs);

    std::tm now_tm{};
    if (!safeLocalTime(now_time_t, now_tm)) {
        now_tm.tm_year = 70;
        now_tm.tm_mon = 0;
        now_tm.tm_mday = 1;
    }

    // 2. 线程 ID（跨平台兼容标准流输出格式）
    std::ostringstream tid_oss;
    tid_oss << std::this_thread::get_id();
    const std::string tid = tid_oss.str();

    // 3. 级别与位置
    const char* level_str = " UNKN";
    switch (level) {
        case LogLevel::DEBUG:   level_str = "DEBUG"; break;
        case LogLevel::INFO:    level_str = " INFO"; break;
        case LogLevel::WARNING: level_str = " WARN"; break;
        case LogLevel::ERROR:   level_str = "ERROR"; break;
        default:                level_str = " UNKN"; break;
    }
    const std::string_view base_file = GetBaseFileName(file);
    const char* func_str = func ? func : "UnknownFunc";

    // 4. 栈上格式化头部，预分配总容量后直接拼接消息
    char header[256];
    const int n = std::snprintf(
        header, sizeof(header),
        "[%04d-%02d-%02d %02d:%02d:%02d.%03lld][Thread %s][%s][%.*s:%d (%s)] ",
        now_tm.tm_year + 1900,
        now_tm.tm_mon + 1,
        now_tm.tm_mday,
        now_tm.tm_hour,
        now_tm.tm_min,
        now_tm.tm_sec,
        static_cast<long long>(ms),
        tid.c_str(),
        level_str,
        static_cast<int>(base_file.size()),
        base_file.data(),
        line,
        func_str);

    std::string out;
    if (n > 0) {
        const auto header_len = static_cast<std::size_t>(n);
        if (header_len < sizeof(header)) {
            out.reserve(header_len + msg.size());
            out.append(header, header_len);
        } else {
            // 超长函数名/文件名回退动态缓冲
            std::string full_header(header_len + 1, '\0');
            const int m = std::snprintf(
                full_header.data(), full_header.size(),
                "[%04d-%02d-%02d %02d:%02d:%02d.%03lld][Thread %s][%s][%.*s:%d (%s)] ",
                now_tm.tm_year + 1900,
                now_tm.tm_mon + 1,
                now_tm.tm_mday,
                now_tm.tm_hour,
                now_tm.tm_min,
                now_tm.tm_sec,
                static_cast<long long>(ms),
                tid.c_str(),
                level_str,
                static_cast<int>(base_file.size()),
                base_file.data(),
                line,
                func_str);
            if (m > 0) {
                full_header.resize(static_cast<std::size_t>(m));
                out.reserve(full_header.size() + msg.size());
                out.append(full_header);
            }
        }
    }
    out.append(msg);
    return out;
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
