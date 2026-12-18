# LSX_LIB::Logger 模块使用说明

## 先跑一个可验证的例子

**要做的事：给设备保留可追溯日志。** 设置输出模式、最低等级与保留行数；创建日志对象，写入若干等级的消息，再检查文件、轮转窗口和错误计数。

从项目根目录执行（先按[入门步骤](../README.md)配置 `build/check`；多配置生成器加 `--config Release` 和 `-C Release`）：

```sh
cmake --build build/check --target example_logger lsx_tests --parallel 2
(cd build/check && ctest -V -R '^example_logger$')
```

- **成功时：**看到“文件轮转与级别过滤验证通过”；测试使用临时文件，不在当前目录留下日志。
- **常见问题：**无输出时先看级别过滤，再检查目录权限和错误计数。同一路径的并行写入者应使用一致的保留行数。
- **跟着源码读：**[可执行演示](../../examples/example_logger.cpp) · [模块断言](../../examples/test_logger.cpp)。在 Linux x86 单配置构建中可运行 `./build/check/x86/bin/lsx_tests test_logger.cpp`；其他目标路径见[平台说明](../Platforms/README.md)。


### 从第一条日志开始

包含 `Logger/Logger.h`，用 `LoggerConfig` 指定 `level`、`mode`，创建 `Logger` 后调用 `LSX_LOG_INFO(logger, "启动")`。宏自动传入文件名、行号和函数名。运行时可用 `SetLogLevel()` 调节过滤级别，用 `SetOutputMode()` 切换到初始化时已配置的文件路径。

选 `OutputMode::File` 时先准备可写目录。正数 `maxLines` 限制文件保留的行数。示例把文件上限设为三行并写入五条消息，调用 `Flush()` 后重新读取文件，确认首行是第 3 条、末行是第 5 条，同时确认低级别日志被过滤。专项用例覆盖并发写入、格式元数据和轮转。


## 1. 简介

`LSX_LIB::Logger` 是一个为 C++ 应用程序设计的轻量级、多功能日志模块。它旨在提供一种简单易用且功能丰富的日志记录方案，主要特性包括：

* **多线程安全**：内部使用互斥锁和原子操作确保在多线程环境下的安全写入。
* **跨平台设计**：主要依赖 C++ 标准库，方便在 Linux 和 Windows 等平台上编译和运行。
* **日志级别控制**：支持 DEBUG, INFO, WARNING, ERROR 四种日志级别，并可以动态调整。
* **多种输出目标**：支持输出到控制台 (Console) 和本地文件 (File)。
* **动态输出切换**：可以在运行时动态切换日志的输出目标。
* **日志轮转**：文件输出模式下，支持按最大行数限制进行日志轮转（保留最新的 N 行）。
* **灵活配置**：通过 `LoggerConfig` 结构体在创建 Logger 实例时进行初始化配置。
* **清晰的日志格式**：包含时间戳（精确到毫秒）、线程ID、日志级别、代码位置（文件名、行号、函数名）和日志消息。
* **便捷的宏定义**：提供 `LSX_LOG_DEBUG`, `LSX_LOG_INFO` 等宏，简化日志调用。

## 2. 开始使用

### 2.1 文件结构

模块的主要文件位于 `LSX_LIB/Logger/` 目录下：

```
LSX_LIB/Logger
├── Include/
│   ├── LogCommon.h      // 定义日志级别、输出模式、配置结构体
│   ├── LogFormatter.h   // 日志格式化器声明
│   ├── LogWriter.h      // 日志输出器接口及派生类声明
│   ├── Logger.h         // 日志管理器声明 (主要包含的头文件)
├──  src/
│   ├── LogFormatter.cpp // 日志格式化器实现
│   ├── Logger.cpp       // 日志管理器实现
│   ├── LogWriter.cpp    // ConsoleWriter, FileWriter 实现
```

### 2.2 集成到项目

1.  **包含头文件**：
    在您的 C++源文件中，主要包含 `Logger.h` 即可，它会间接包含其他必要的模块内头文件。

    ```cpp
    #include "Logger/Logger.h" // 假设 LSX_LIB 目录在您的包含路径中，或者使用相对路径
    ```

2.  **命名空间**：
    模块的所有组件都位于 `LSX_LIB::Logger` 命名空间下。

    ```cpp
    // 使用 using 指令简化调用
    using namespace LSX_LIB::Logger;
    // 或者显式指定命名空间
    // LSX_LIB::Logger::LoggerConfig config;
    ```

### 2.3 编译与链接

在应用的 CMake 项目中调用 `add_subdirectory(path/to/liblsx liblsx)`，然后链接 `lsx_static`。若构建配置选择 `TARGET_TYPE=shared`，链接 `lsx_shared`。库目标会传递头文件路径、C++17 和线程依赖。完整写法见 [CMake 集成](../../README.md#集成到其他-cmake-项目)。

## 3. 核心概念

### 3.1 `LoggerConfig` 结构体

用于在创建 `Logger` 实例时进行初始化配置。

```cpp
struct LoggerConfig {
    LogLevel level = LogLevel::INFO;       // 默认日志级别
    OutputMode mode = OutputMode::Console; // 默认输出模式
    std::string filepath = "app.log";    // 默认日志文件路径 (用于文件输出)
    int maxLines = 1000;                 // 默认文件最大行数 (用于文件输出)

    // 构造函数
    LoggerConfig() = default;
    LoggerConfig(LogLevel lvl, OutputMode m, std::string path, int lines);
};
```

* `level`: 初始化时的日志记录级别。
* `mode`: 初始化时的日志输出模式。
* `filepath`: 如果输出模式为 `File`，此路径指定日志文件的位置。使用相对路径时，以首次成功建立文件写入器时的工作目录为准。例如在目录 A 启用文件输出后，即使切换到目录 B，再从控制台切回文件模式，日志仍写入 A。若初始模式为控制台，则在首次启用文件输出时才解析路径。若要更换目标，请新建 Logger。
* `maxLines`: 如果输出模式为 `File`，此参数指定日志文件的最大行数。当超过此行数时，最旧的日志将被丢弃。

### 3.2 `LogLevel` 枚举

定义了四种日志级别，级别越低，数值越小：

* `LogLevel::DEBUG` (0): 用于详细的调试信息。
* `LogLevel::INFO` (1): 用于常规的程序运行信息。
* `LogLevel::WARNING` (2): 用于潜在问题或非严重错误。
* `LogLevel::ERROR` (3): 用于严重错误，可能影响程序正常运行。

当设置某个日志级别后，只有等于或高于该级别的日志才会被记录。例如，设置为 `INFO`，则 `DEBUG` 级别的日志将被忽略。

### 3.3 `OutputMode` 枚举

定义了两种日志输出模式：

* `OutputMode::Console`: 日志输出到标准控制台 (`std::cout`)。
* `OutputMode::File`: 日志输出到通过 `LoggerConfig::filepath` 指定的文件。

## 4. 基本用法

### 4.1 创建 Logger 实例

首先，配置 `LoggerConfig` 对象，然后用它来创建 `Logger` 实例。

```cpp
#include "Logger/Logger.h"

int main() {
    LSX_LIB::Logger::LoggerConfig config;
    config.level = LSX_LIB::Logger::LogLevel::DEBUG; // 记录所有 DEBUG 及以上级别的日志
    config.mode = LSX_LIB::Logger::OutputMode::Console; // 输出到控制台
    config.filepath = "my_application.log"; // 如果切换到文件模式，这是文件名
    config.maxLines = 2000;                 // 文件模式下的最大行数

    LSX_LIB::Logger::Logger logger(config); // 创建 Logger 实例

    // ... 开始使用 logger
    return 0;
}
```

### 4.2 使用日志宏记录日志

为了方便记录日志并自动包含代码位置信息，推荐使用提供的日志宏。这些宏需要一个 `Logger` 实例作为第一个参数。

```cpp
// 假设 logger 实例已创建

LSX_LOG_DEBUG(logger, "这是一个调试信息，变量 x = " + std::to_string(some_variable));
LSX_LOG_INFO(logger, "用户登录成功: user_id=" + userId);
LSX_LOG_WARNING(logger, "配置文件部分参数缺失，使用默认值。");
LSX_LOG_ERROR(logger, "数据库连接失败: " + db_error_message);
```

这些宏会自动填充当前文件名 (`__FILE__`)、行号 (`__LINE__`) 和函数名 (`__func__`)。

如果您不想使用宏，也可以直接调用 `Log` 方法：

```cpp
logger.Log(LSX_LIB::Logger::LogLevel::INFO, "手动调用 Log 方法", __FILE__, __LINE__, __func__);
```

## 5. 功能详解与动态控制

### 5.1 动态修改日志级别

可以在程序运行时改变日志的记录级别。

```cpp
// 将日志级别提升到 WARNING，此后 DEBUG 和 INFO 级别的日志将被忽略
logger.SetLogLevel(LSX_LIB::Logger::LogLevel::WARNING);

// 获取当前日志级别
LSX_LIB::Logger::LogLevel currentLevel = logger.GetLogLevel();
if (currentLevel == LSX_LIB::Logger::LogLevel::WARNING) {
    LSX_LOG_INFO(logger, "当前级别是 WARNING (这条INFO不会被记录)"); // 不会输出
}
LSX_LOG_WARNING(logger, "这条 WARNING 会被记录。"); // 会输出
```

### 5.2 动态切换输出模式

可以在控制台输出和文件输出之间动态切换。

```cpp
// 切换到文件输出模式
// 文件路径和最大行数将使用 Logger 构造时 LoggerConfig 中提供的值
logger.SetOutputMode(LSX_LIB::Logger::OutputMode::File);
LSX_LOG_INFO(logger, "这条日志现在会写入文件: " + config.filepath);

// 切换回控制台输出
logger.SetOutputMode(LSX_LIB::Logger::OutputMode::Console);
LSX_LOG_INFO(logger, "这条日志现在会输出到控制台。");

// 获取当前输出模式
LSX_LIB::Logger::OutputMode currentMode = logger.GetOutputMode();
```

### 5.3 文件日志详解 (`FileWriter`)

当输出模式为 `File` 时：

* **`filepath`**: 日志将写入 `LoggerConfig` 中或通过 `Logger` 构造函数设置的 `filepath` 指定的文件。如果文件不存在，会被创建。
* **`maxLines`**：按物理行而不是按调用次数计数。LF、CRLF 换行均可，一条消息末尾已有换行时不会再补一行空白。打开时顺序读取旧文件，仅在内存保留末尾 N 行，文件超限或末行缺换行时先整理。
* **轮转与性能**：未满时追加，超限则在同一目录用独立短文件名写临时快照（不在原文件名后追加后缀），写入、刷新、关闭均成功后再替换原文件。每次调用中的多行只处理一次替换；保持严格单文件末 N 行时，每次超限仍需写出整个窗口，开销与保留的字节数成正比。高频路径请在业务端合并写入、限制日志级别或另选分段日志策略。
* **路径所有权**：使用应用私有、可读写的目录及普通文件，不使用软链接。相同进程、相同规范化路径、相同上限的实例共享窗口；上限冲突会拒绝新写入器，错误计数为 1。不要用硬链接、多个进程或外部轮转程序同时管理同一文件。POSIX 快照替换后新文件仅所有者可读写。
* **`Flush()` 与错误**：每次文件写入都会刷新并关闭；这不是断电持久化。检查 `logger.FileErrorCount()`（独立输出器用 `ErrorCount()`），而非仅检查模式。计数属于当前共享文件状态，切换到控制台前先读取；重新打开后可能重新计数。追加失败可能留下半行；轮转快照提交前失败则不覆盖旧文件。修复权限、目录或配置后可重新创建输出器。

    ```cpp
    logger.SetOutputMode(LSX_LIB::Logger::OutputMode::File);
    for (int i = 0; i < 10; ++i) { // 假设 maxLines = 5
        LSX_LOG_INFO(logger, "文件日志行 " + std::to_string(i + 1));
    }
    // 此时 "my_application.log" 文件中应包含 "文件日志行 6" 到 "文件日志行 10"
    logger.Flush();
    if (logger.FileErrorCount() != 0) {
        std::cerr << "日志输出异常，请检查路径、权限和磁盘可用空间" << std::endl;
    }
    ```

### 5.4 日志格式

默认的日志输出格式如下：

`[YYYY-MM-DD HH:MM:SS.mmm][Thread <ID>][<LEVEL>][<filename>:<line> (<function>)] <message>`

* `YYYY-MM-DD HH:MM:SS.mmm`: 年-月-日 时:分:秒.毫秒 (例如: `[2024-05-12 15:30:05.123]`)
* `Thread <ID>`: 当前线程的ID (例如: `[Thread 140123456789012]`)
* `<LEVEL>`: 日志级别，如 `DEBUG`, ` INFO`, ` WARN`, `ERROR` (注意为了对齐，部分级别字符串前后有空格)。
* `<filename>:<line> (<function>)`: 日志发生处的源文件名、行号和函数名 (例如: `[main.cpp:42 (my_function)]`)。仅显示最后一个 `/` 或 `\` 后的文件名；即使在 POSIX 上，源码标签中的反斜线也视为分隔符。这条规则不用于日志输出路径。
* `<message>`: 实际的日志消息内容。

### 5.5 线程安全

`Logger` 模块设计为线程安全的：

* 对日志输出器 (`LogWriter`) 的访问（包括写入日志和切换输出器）通过 `std::mutex`进行保护。
* 日志级别 (`current_log_level_`) 使用 `std::atomic` 进行管理，其读写是原子操作，避免了数据竞争。

因此，您可以在多个线程中共享同一个 `Logger` 实例并安全地记录日志。

## 6. 完整示例参考

```c++
#include "Logger/Logger.h"
#include <iostream>
#include <vector>
#include <thread>
#include <chrono> 
#include <fstream>  

// 辅助函数：读取文件最后 N 行 (仅为测试查看，非日志库一部分)
void PrintLastNLines(const std::string& filepath, int n) {
    std::ifstream file(filepath);
    if (!file.is_open()) {
        std::cout << "Test Info: Could not open file " << filepath << " to check content." << std::endl;
        return;
    }
    std::cout << "\n--- Checking last lines of " << filepath << " ---" << std::endl;
    std::deque<std::string> lines;
    std::string line;
    while (std::getline(file, line)) {
        lines.push_back(line);
        if (lines.size() > static_cast<size_t>(n)) {
            lines.pop_front();
        }
    }
    for (const auto& l : lines) {
        std::cout << l << std::endl;
    }
    std::cout << "--- End of file check ---" << std::endl;
}


int main() {
    // --- 1. 初始化 Logger ---
    std::cout << "--- Test 1: Initial Console Logging ---" << std::endl;
    LSX_LIB::Logger::LoggerConfig config;
    config.level = LSX_LIB::Logger::LogLevel::DEBUG; // 设置初始级别为 DEBUG
    config.mode = LSX_LIB::Logger::OutputMode::Console;
    config.filepath = "test_app.log"; // 文件名
    config.maxLines = 5;             // 文件输出时，最大行数设置为5，方便测试轮转

    LSX_LIB::Logger::Logger logger(config);

    // 使用宏进行日志记录
    LSX_LOG_DEBUG(logger, "This is a debug message.");
    LSX_LOG_INFO(logger, "Application starting...");
    LSX_LOG_WARNING(logger, "This is a warning message.");
    LSX_LOG_ERROR(logger, "An error occurred!");

    // --- 2. 动态修改日志级别 ---
    std::cout << "\n--- Test 2: Changing Log Level to WARNING ---" << std::endl;
    logger.SetLogLevel(LSX_LIB::Logger::LogLevel::WARNING);
    std::cout << "Current log level: "
              << static_cast<int>(logger.GetLogLevel()) // INFO: 0 DEBUG, 1 INFO, 2 WARNING, 3 ERROR
              << " (WARNING)" << std::endl;

    LSX_LOG_DEBUG(logger, "This debug message should NOT be seen.");
    LSX_LOG_INFO(logger, "This info message should NOT be seen.");
    LSX_LOG_WARNING(logger, "This warning (after level change) SHOULD be seen.");
    LSX_LOG_ERROR(logger, "This error (after level change) SHOULD be seen.");

    // 恢复 DEBUG 级别用于后续测试
    logger.SetLogLevel(LSX_LIB::Logger::LogLevel::DEBUG);
    std::cout << "Log level reset to DEBUG." << std::endl;

    // --- 3. 动态切换到文件输出 ---
    std::cout << "\n--- Test 3: Switching to File Output (maxLines=5) ---" << std::endl;
    logger.SetOutputMode(LSX_LIB::Logger::OutputMode::File);
    std::cout << "Current output mode: "
              << (logger.GetOutputMode() == LSX_LIB::Logger::OutputMode::File ? "File" : "Console")
              << std::endl;

    LSX_LOG_INFO(logger, "File Log: Message 1");
    LSX_LOG_INFO(logger, "File Log: Message 2");
    LSX_LOG_INFO(logger, "File Log: Message 3");
    LSX_LOG_INFO(logger, "File Log: Message 4");
    LSX_LOG_INFO(logger, "File Log: Message 5");
    LSX_LOG_INFO(logger, "File Log: Message 6 (this should cause oldest to be removed)");
    LSX_LOG_INFO(logger, "File Log: Message 7 (and this too)");
    
    logger.Flush(); // 确保所有内容已写入文件
    PrintLastNLines(config.filepath, config.maxLines + 2); // 打印文件内容检查，多打几行以防万一

    // --- 4. 切换回控制台输出 ---
    std::cout << "\n--- Test 4: Switching back to Console Output ---" << std::endl;
    logger.SetOutputMode(LSX_LIB::Logger::OutputMode::Console);
    LSX_LOG_INFO(logger, "Switched back to console. This message should be on console.");


    // --- 5. 多线程测试 ---
    std::cout << "\n--- Test 5: Multithreading Test (logging to console) ---" << std::endl;
    // 为了清晰，切换回控制台，或者可以再切换到一个新的日志文件
    // logger.SetOutputMode(LSX_LIB::Logger::OutputMode::Console);

    std::vector<std::thread> threads;
    int num_threads = 3;
    int messages_per_thread = 4;

    for (int i = 0; i < num_threads; ++i) {
        threads.emplace_back([&logger, i, messages_per_thread]() {
            for (int j = 0; j < messages_per_thread; ++j) {
                std::string msg = "Thread " + std::to_string(i) + " says: Hello! Count " + std::to_string(j);
                LSX_LOG_INFO(logger, msg);
                std::this_thread::sleep_for(std::chrono::milliseconds(5)); // 短暂休眠模拟工作
            }
        });
    }

    for (auto& t : threads) {
        if (t.joinable()) {
            t.join();
        }
    }
    std::cout << "Multithreading test finished." << std::endl;

    // 测试文件输出的线程安全性 (可选，可以配置一个新的文件)
    std::cout << "\n--- Test 6: Multithreading Test (logging to file 'multithread_test.log') ---" << std::endl;
    LSX_LIB::Logger::LoggerConfig mt_file_config;
    mt_file_config.level = LSX_LIB::Logger::LogLevel::DEBUG;
    mt_file_config.mode = LSX_LIB::Logger::OutputMode::File;
    mt_file_config.filepath = "multithread_app.log";
    mt_file_config.maxLines = 10; // (num_threads * messages_per_thread) should be > maxLines to see rotation
                                   // e.g. 3*4 = 12 lines, maxLines = 10, so 2 lines rotate out

    LSX_LIB::Logger::Logger mt_file_logger(mt_file_config);
    threads.clear();
     for (int i = 0; i < num_threads; ++i) {
        threads.emplace_back([&mt_file_logger, i, messages_per_thread]() {
            for (int j = 0; j < messages_per_thread; ++j) {
                std::string msg = "MTFile Thread " + std::to_string(i) + " message " + std::to_string(j);
                LSX_LOG_DEBUG(mt_file_logger, msg);
                 std::this_thread::sleep_for(std::chrono::milliseconds(2));
            }
        });
    }
    for (auto& t : threads) {
        if (t.joinable()) {
            t.join();
        }
    }
    mt_file_logger.Flush();
    std::cout << "Multithreading file log test finished. Check " << mt_file_config.filepath << std::endl;
    PrintLastNLines(mt_file_config.filepath, mt_file_config.maxLines + 2);


    std::cout << "\n--- All tests completed. ---" << std::endl;
    return 0;
}
```

* 使用 `LoggerConfig` 初始化 `Logger`。
* 通过日志宏记录不同级别的日志。
* 动态更改日志级别并观察效果。
* 动态切换输出模式（控制台与文件之间）并观察效果。
* 测试文件日志的 `maxLines` 轮转行为。
* 在多线程环境中记录日志以验证线程安全性。

## 7. 注意事项与最佳实践

* **Logger 实例管理**：本模块中的 `Logger` 类本身并未实现为单例模式。您需要自行管理 `Logger` 实例的生命周期（例如，作为全局变量、静态成员，或通过依赖注入传递）。
* **性能考虑**：日志记录，特别是文件I/O和复杂的格式化，本身具有一定的性能开销。虽然此模块已考虑线程安全，但在极高并发和性能敏感的场景下，可以考虑更高级的异步日志方案（本模块未直接提供）。
* **文件路径与权限**：当使用文件输出时，请确保指定的 `filepath` 对于应用程序是可写的。目录也必须允许创建和替换临时文件。
* **错误处理**：请在文件输出模式中检查 `FileErrorCount()`；不要把错误再写回同一日志。
* **头文件包含**：通常情况下，您只需要 `#include "Logger/Logger.h"`。

---