#include "Logger.h"
#include <iostream>
#include <limits>

namespace LSX_LIB {
namespace Logger {

Logger::Logger(const LoggerConfig& config)
    : current_log_level_(config.level),
      formatter_(),
      writer_(nullptr), // 初始化为空指针
      config_filepath_(config.filepath),
      config_max_lines_(config.maxLines > 0 ? config.maxLines : 1000), // 确保max_lines有效
      current_output_mode_(config.mode) {
    if (config_filepath_.empty() && config.mode == OutputMode::File) {
        std::cerr << "[LIBLSX] Logger Warning: File output mode selected but no filepath provided. Defaulting to 'app.log'." << std::endl;
        config_filepath_ = "app.log";
    }
    SetOutputMode(config.mode); // 根据初始配置设置输出器
}

Logger::~Logger() {
    try {
        Flush();
    } catch (...) {
        // 析构函数不可抛出异常
    }
}

bool Logger::ShouldLog(LogLevel level) const noexcept {
    return level >= current_log_level_.load(std::memory_order_relaxed);
}

void Logger::Log(LogLevel msg_level,
                 const std::string& msg,
                 const char* file,
                 int line,
                 const char* func) {
    // 1. 级别过滤
    // 使用 memory_order_relaxed 因为日志级别的读取不依赖于其他内存操作的严格顺序
    if (!ShouldLog(msg_level)) {
        return;
    }

    // 2. 格式化日志消息
    std::string formatted_msg = formatter_.Format(msg_level, msg, file, line, func);

    // 3. 输出日志 (线程安全)
    std::lock_guard<std::mutex> lock(writer_mutex_);
    if (writer_) {
        writer_->Write(formatted_msg);
    } else {
        // 备用输出，例如当 writer_ 意外为空时
        std::cerr << "[LIBLSX] Logger Error: Log writer is not initialized. Message: " << formatted_msg << std::endl;
    }
}

void Logger::SetOutputMode(OutputMode mode) {
    std::lock_guard<std::mutex> lock(writer_mutex_);
    if (!custom_writer_ && mode == current_output_mode_ && writer_ != nullptr) {
        return;
    }

    // 强异常安全：先构造新的 writer，成功后才替换旧 writer
    std::unique_ptr<LogWriter> next_writer;
    OutputMode next_mode = mode;
    std::string next_path = config_filepath_;

    if (mode == OutputMode::Console) {
        next_writer = std::make_unique<ConsoleWriter>();
    } else { // OutputMode::File
        if (next_path.empty()) {
            std::cerr << "[LIBLSX] Logger Error: Cannot switch to File output mode. Filepath is empty." << std::endl;
            next_writer = std::make_unique<ConsoleWriter>();
            next_mode = OutputMode::Console;
            std::cerr << "[LIBLSX] Logger Warning: Switched back to Console output due to empty filepath." << std::endl;
        } else {
            auto file = std::make_unique<FileWriter>(next_path, config_max_lines_);
            file->RememberPath(next_path);
            next_writer = std::move(file);
        }
    }

    if (writer_) {
        writer_->Flush();
    }
    writer_ = std::move(next_writer);
    config_filepath_ = std::move(next_path);
    current_output_mode_ = next_mode;
    custom_writer_ = false;
}

void Logger::SetFilePath(const std::string& path, std::size_t maxLines) {
    std::lock_guard<std::mutex> lock(writer_mutex_);
    const auto maxAllowed = static_cast<std::size_t>((std::numeric_limits<int>::max)());
    const int lines = maxLines > maxAllowed ? (std::numeric_limits<int>::max)()
                                            : (maxLines ? static_cast<int>(maxLines) : 1000);
    if (!custom_writer_ && current_output_mode_ == OutputMode::File) {
        std::string resolved = path;
        auto* previous = static_cast<FileWriter*>(writer_.get());
        if (previous) previous->Flush();
        std::unique_ptr<FileWriter> file(new FileWriter(resolved, lines, previous));
        if (!file->state_) {
            if (previous) previous->RecordError();
            return;
        }
        file->RememberPath(resolved);
        writer_ = std::move(file);
        config_filepath_ = std::move(resolved);
        config_max_lines_ = lines;
    } else {
        config_filepath_ = path;
        config_max_lines_ = lines;
    }
}

void Logger::SetCustomWriter(std::unique_ptr<LogWriter> writer) {
    if (!writer) return;
    std::lock_guard<std::mutex> lock(writer_mutex_);
    if (writer_) {
        writer_->Flush();
    }
    writer_ = std::move(writer);
    custom_writer_ = true;
}

OutputMode Logger::GetOutputMode() const {
    std::lock_guard<std::mutex> lock(writer_mutex_);
    return current_output_mode_;
}

void Logger::SetLogLevel(LogLevel new_level) {
    current_log_level_.store(new_level, std::memory_order_release);
}

LogLevel Logger::GetLogLevel() const {
    return current_log_level_.load(std::memory_order_acquire);
}

std::size_t Logger::FileErrorCount() const {
    std::lock_guard<std::mutex> lock(writer_mutex_);
    if (custom_writer_) {
        if (const auto* fw = dynamic_cast<const FileWriter*>(writer_.get())) {
            return fw->ErrorCount();
        }
        if (const auto* rfw = dynamic_cast<const RotatingFileWriter*>(writer_.get())) {
            return rfw->ErrorCount();
        }
        return 0;
    }
    if (current_output_mode_ != OutputMode::File) return 0;
    return writer_ ? static_cast<const FileWriter&>(*writer_).ErrorCount() : 1;
}

void Logger::Flush() {
    std::lock_guard<std::mutex> lock(writer_mutex_);
    if (writer_) {
        writer_->Flush();
    }
}

} // namespace Logger
} // namespace LSX_LIB
