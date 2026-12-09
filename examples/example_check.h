#pragma once

#include <exception>
#include <iostream>
#include <stdexcept>

namespace example {

// Release 构建也验证结果，错误由 main 捕获并返回非零退出码。
inline void check(bool condition, const char* message)
{
    if (!condition)
        throw std::runtime_error(message);
}

inline int fail(const std::exception& error)
{
    std::cerr << "示例验证失败 " << error.what() << '\n';
    return 1;
}

} // namespace example
