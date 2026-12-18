#pragma once

#include "example_check.h"

#include <cstdio>
#include <cstdlib>
#include <string>
#ifdef _WIN32
# ifndef NOMINMAX
#  define NOMINMAX
# endif
# ifndef WIN32_LEAN_AND_MEAN
#  define WIN32_LEAN_AND_MEAN
# endif
# include <windows.h>
# undef ERROR // Logger::LogLevel::ERROR
#else
# include <sys/stat.h>
# include <unistd.h>
#endif

namespace example {

// 每个样例独占一个已创建的临时文件。POSIX 路径保持简短以便用于 Unix socket。
class TemporaryFile
{
public:
    TemporaryFile()
    {
#ifdef _WIN32
        char dir[MAX_PATH + 1]{}, name[MAX_PATH + 1]{};
        const DWORD n = ::GetTempPathA(MAX_PATH, dir);
        check(n > 0 && n < MAX_PATH && ::GetTempFileNameA(dir, "lsx", 0, name), "创建临时文件");
#else
        char name[] = "/tmp/liblsx-example-XXXXXX";
        const int fd = ::mkstemp(name);
        check(fd >= 0, "创建临时文件");
        ::close(fd);
#endif
        path = name;
    }

    ~TemporaryFile() { std::remove(path.c_str()); }
    TemporaryFile(const TemporaryFile&) = delete;
    TemporaryFile& operator=(const TemporaryFile&) = delete;

    std::string sharedKey() const
    {
#ifdef _WIN32
        return "lsx_" + std::to_string(::GetCurrentProcessId()) + "_" +
               path.substr(path.find_last_of("/\\") + 1);
#else
        return path; // ftok 需要一个已存在的文件
#endif
    }

    std::string path;
};

// 仅操作唯一、非递归的临时目录与模拟 GPIO 文件。
class SimulatedGpio
{
    TemporaryFile marker_;
public:
    const std::string path = marker_.path + ".gpio";
    const std::string value = path + "/value";

    SimulatedGpio()
    {
#ifdef _WIN32
        check(::CreateDirectoryA(path.c_str(), nullptr) != 0, "创建模拟 GPIO 目录");
#else
        check(::mkdir(path.c_str(), 0700) == 0, "创建模拟 GPIO 目录");
#endif
    }

    ~SimulatedGpio()
    {
        std::remove(value.c_str());
#ifdef _WIN32
        ::RemoveDirectoryA(path.c_str());
#else
        ::rmdir(path.c_str());
#endif
    }
};

} // namespace example
