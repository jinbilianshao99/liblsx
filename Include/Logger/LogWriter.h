/**
 * @file LogWriter.h
 * @brief 数据传输工具库 - 日志模块输出器接口及实现
 * @details 定义了 LSX_LIB::Logger 命名空间下的日志输出器接口 LogWriter
 * 以及其两个具体实现类 ConsoleWriter (控制台输出) 和 FileWriter (文件输出)。
 * LogWriter 接口定义了日志输出的基本行为 (`Write`, 可选 `Flush`)。
 * ConsoleWriter 将格式化后的日志直接输出到标准输出。
 * FileWriter 将格式化后的日志写入指定文件，并支持基于行数的文件大小限制和轮转。
 * 这些输出器通常由 Logger 类内部使用，负责将最终的日志字符串发送到目标。
 * @author 连思鑫（liansixin）
 * @date 2025年5月13日
 * @version 1.0
 *
 * ### 核心功能
 * - **抽象输出接口**: 定义日志输出的标准接口，支持多态。
 * - **控制台输出**: ConsoleWriter 实现将日志写入控制台。
 * - **文件输出**: FileWriter 实现将日志写入文件，支持文件路径和最大行数配置。
 * - **文件轮转**: FileWriter 超限时通过同目录临时快照替换，保留最近 N 个物理行。
 * - **刷新**: FileWriter 提供 Flush 方法，强制将缓冲区内容写入文件。
 *
 * ### 使用示例
 *
 * @code
 * #include "LogWriter.h" // 包含 LogWriter 接口和实现类定义
 * #include <iostream>
 * #include <vector>
 * #include <thread>
 * #include <chrono>
 * #include <memory> // For std::unique_ptr
 *
 * // 示例：直接使用 ConsoleWriter
 * void use_console_writer() {
 * LSX_LIB::Logger::ConsoleWriter console_writer;
 * console_writer.Write("This message goes to the console.");
 * }
 *
 * // 示例：直接使用 FileWriter
 * void use_file_writer() {
 * // 创建一个 FileWriter，写入到 "test_log.txt"，最大 5 行
 * LSX_LIB::Logger::FileWriter file_writer("test_log.txt", 5);
 *
 * std::cout << "Writing to file..." << std::endl;
 * for (int i = 0; i < 10; ++i) {
 * file_writer.Write("Line " + std::to_string(i));
 * std::this_thread::sleep_for(std::chrono::milliseconds(10)); // 模拟写入间隔
 * }
 *
 * file_writer.Flush(); // 强制刷新缓冲区到文件
 * std::cout << "Finished writing to file. Check test_log.txt" << std::endl;
 * // 文件内容应该只有最后 5 行
 * }
 *
 * int main() {
 * use_console_writer();
 * use_file_writer();
 *
 * // 通常 LogWriter 的实例由 Logger 类管理和使用
 * // 例如在 Logger::Log 方法内部:
 * // writer_->Write(formatted_message);
 *
 * std::cout << "主线程退出。" << std::endl;
 * return 0;
 * }
 * @endcode
 *
 * ### 注意事项
 * - **抽象基类**: LogWriter 是一个抽象基类，不能直接实例化。
 * - **Logger 内部使用**: 这些输出器通常由 Logger 类内部根据配置动态创建和管理。应用程序代码一般通过 Logger 接口进行日志记录。
 * - **线程安全**: 同进程规范化路径、相同上限的 FileWriter 共享写入锁和滚动状态，不支持外部程序同时写入。
 * - **文件轮转实现**: 同目录临时快照写入、刷新和关闭均成功后才替换原文件；失败后查询 ErrorCount()。
 * - **Flush**: 每次写入即刷新并关闭，Flush 等在途写入，不提供断电持久性保证。
 */

#ifndef LSX_LIB_LOGGER_LOG_WRITER_H
#define LSX_LIB_LOGGER_LOG_WRITER_H
#pragma once
#include <memory>
#include <string>
#include <fstream>
#include <iostream>
#include <vector>
#include <deque>
#include <mutex>
#include <utility>


/**
 * @brief LSX 库的根命名空间。
 */
namespace LSX_LIB {
    /**
     * @brief 日志相关的命名空间。
     * 包含日志系统相关的类和工具。
     */
    namespace Logger {

        /**
         * @brief 抽象日志输出器接口。
         * 定义了日志输出的基本行为，是一个纯虚类。
         * 具体的输出目标（控制台、文件等）需要实现此接口。
         */
        // 抽象输出器接口
        class LogWriter {
        public:
            /**
             * @brief 虚析构函数。
             * 确保通过基类指针删除派生类对象时，能够正确调用派生类的析构函数，释放所有资源。
             */
            virtual ~LogWriter() = default;
            /**
             * @brief 写入日志文本。
             * 纯虚函数，派生类必须实现此方法来将格式化后的日志文本输出到目标。
             *
             * @param text 格式化后的日志文本字符串。
             */
            virtual void Write(const std::string& text) = 0;
            /**
             * @brief 刷新日志缓冲区（可选）。
             * 虚函数，派生类可以重写此方法来强制将缓冲的数据写入目标（例如，刷新文件流）。
             * 默认实现为空操作。
             */
            virtual void Flush() {}; // 可选的 Flush 方法
        };

        /**
         * @brief 控制台日志输出器。
         * LogWriter 接口的具体实现，将日志文本输出到标准控制台。
         */
        // 控制台输出器
        class ConsoleWriter : public LogWriter {
        public:
            /**
             * @brief 默认构造函数。
             * 初始化 ConsoleWriter 对象。
             */
            ConsoleWriter() = default;
            /**
             * @brief 写入日志文本到控制台。
             * 实现 LogWriter::Write 方法，将文本输出到标准输出 (std::cout)。
             *
             * @param text 格式化后的日志文本字符串。
             */
            void Write(const std::string& text) override;
            // ConsoleWriter 通常不需要 Flush，因为控制台输出通常是立即的
        };

        /**
         * @brief 文件日志输出器。
         * LogWriter 接口的具体实现，将日志文本写入指定文件。
         * 支持基于行数的文件大小限制和简单的文件轮转。
         */
        // 文件输出器
        class FileWriter : public LogWriter {
        public:
            /**
             * @brief 构造函数。
             * 初始化 FileWriter 对象，尝试打开指定的日志文件。
             *
             * @param filepath 日志文件的路径。
             * @param max_lines 日志文件的最大行数。达到此行数时会触发轮转。
             */
            FileWriter(const std::string& filepath, int max_lines);
            /**
             * @brief 析构函数。
             * 释放当前写入器持有的共享状态；每次 Write 已刷新并关闭。
             */
            ~FileWriter() override;

            /**
             * @brief 写入日志文本到文件。
             * 实现 LogWriter::Write 方法，将文本添加到内部缓冲区，并在缓冲区达到一定条件时写入文件。
             * 如果达到最大行数，会触发文件轮转。
             *
             * @param text 格式化后的日志文本字符串。
             */
            void Write(const std::string& text) override;
            /**
             * @brief 刷新文件缓冲区。
             * 实现 LogWriter::Flush 方法，强制将内部缓冲区的内容写入文件，并刷新文件流。
             */
            void Flush() override;

            /// 当前共享文件输出器自创建以来的失败次数。无效路径或配置冲突返回 1。
            std::size_t ErrorCount() const;

            FileWriter(const FileWriter&) = delete;
            FileWriter& operator=(const FileWriter&) = delete;

        private:
            friend class Logger;
            FileWriter(const std::string& filepath, int max_lines, const FileWriter* previous);
            void RecordError();
            // Reuse the exact path chosen by the writer, without resolving cwd a second time.
            void RememberPath(std::string& configured) const;
            struct State;
            std::shared_ptr<State> state_;
        };

        /**
         * @brief 按字节或行数滚动的多文件日志输出器（保留持久缓冲 FILE*）。
         * @details 与 FileWriter（单文件保留最近 N 行）互补：当写入超过 maxBytes 或 maxLines 时，
         * 将当前文件重命名为 path.1，历史文件依次向后滚动直至 path.<maxFiles>。
         */
        class RotatingFileWriter : public LogWriter {
        public:
            RotatingFileWriter(const std::string& filePath,
                               std::size_t maxBytes = 10 * 1024 * 1024,
                               std::size_t maxFiles = 5,
                               std::size_t maxLines = 0);
            ~RotatingFileWriter() override;

            void Write(const std::string& text) override;
            void Flush() override;
            std::size_t ErrorCount() const noexcept;

            RotatingFileWriter(const RotatingFileWriter&) = delete;
            RotatingFileWriter& operator=(const RotatingFileWriter&) = delete;

        private:
            struct Impl;
            std::unique_ptr<Impl> impl_;
        };

    } // namespace Logger
} // namespace LSX_LIB

#endif // LSX_LIB_LOGGER_LOG_WRITER_H
