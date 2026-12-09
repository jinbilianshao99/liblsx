#pragma once

#include "example_check.h"

#include <cstdio>
#include <cstdlib>
#include <string>
#include <unistd.h>

namespace example {

// 样例运行之间隔离文件名，退出时清理文件。目录位于 /tmp 以便 Unix socket 路径保持简短。
class TemporaryFile
{
public:
    TemporaryFile()
    {
        char name[] = "/tmp/liblsx-example-XXXXXX";
        const int fd = ::mkstemp(name);
        check(fd >= 0, "创建临时文件");
        ::close(fd);
        path = name;
    }

    ~TemporaryFile() { std::remove(path.c_str()); }
    TemporaryFile(const TemporaryFile&) = delete;
    TemporaryFile& operator=(const TemporaryFile&) = delete;

    std::string path;
};

} // namespace example
