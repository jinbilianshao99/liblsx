/**
 * @file test_framework.h
 * @brief LIBLSX 测试套件 —— 极简测试框架
 * 提供 TEST(套件名, 用例名) 注册宏、断言宏与统一运行入口。
 */
#pragma once

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <stdexcept>
#include <string>
#include <vector>
#include <exception>

namespace lsx_test {

struct TestCase {
    std::string suite;
    std::string name;
    std::string source;
    std::function<void()> fn;
};

inline std::vector<TestCase>& registry() {
    static std::vector<TestCase> r;
    return r;
}

inline int& failure_count() {
    static int c = 0;
    return c;
}

struct Registrar {
    Registrar(const char* suite, const char* name, const char* path, std::function<void()> fn) {
        const std::string source(path);
        registry().push_back({suite, name, source.substr(source.find_last_of("/\\") + 1),
                              std::move(fn)});
    }
};

inline int run_all(const std::vector<std::string>& sources = {}) {
    for (const auto& source : sources) {
        const auto& cases = registry();
        if (std::none_of(cases.begin(), cases.end(), [&](const TestCase& test) { return test.source == source; })) {
            std::fprintf(stderr, "没有为 %s 注册测试用例\n", source.c_str());
            return 2;
        }
    }
    int passed = 0, failed = 0;
    for (const auto& tc : registry()) {
        if (!sources.empty() && std::find(sources.begin(), sources.end(), tc.source) == sources.end()) {
            continue;
        }
        std::printf("[ RUN  ] %s.%s\n", tc.suite.c_str(), tc.name.c_str());
        std::fflush(stdout);
        try {
            tc.fn();
            ++passed;
            std::printf("[ PASS ] %s.%s\n", tc.suite.c_str(), tc.name.c_str());
        } catch (const std::exception& e) {
            ++failed; ++failure_count();
            std::printf("[ FAIL ] %s.%s —— 异常: %s\n", tc.suite.c_str(), tc.name.c_str(), e.what());
        } catch (...) {
            ++failed; ++failure_count();
            std::printf("[ FAIL ] %s.%s —— 未知异常\n", tc.suite.c_str(), tc.name.c_str());
        }
        std::fflush(stdout);
    }
    std::printf("\n========== 测试汇总: %d 通过, %d 失败, 共 %d ==========\n", passed, failed, passed + failed);
    return failed == 0 ? 0 : 1;
}

} // namespace lsx_test

#define LSX_TEST(suite, name) \
    static void lsx_test_##suite##_##name(); \
    static lsx_test::Registrar lsx_reg_##suite##_##name(#suite, #name, __FILE__, lsx_test_##suite##_##name); \
    static void lsx_test_##suite##_##name()

#define LSX_EXPECT_TRUE(cond) \
    do { if (!(cond)) { std::printf("    断言失败: %s (%s:%d)\n", #cond, __FILE__, __LINE__); throw std::runtime_error(#cond); } } while (0)

#define LSX_EXPECT_EQ(a, b) \
    do { if (!((a) == (b))) { std::printf("    断言失败: %s == %s (%s:%d)\n", #a, #b, __FILE__, __LINE__); throw std::runtime_error(std::string(#a) + " == " + #b); } } while (0)

#define LSX_EXPECT_NEAR(a, b, eps) \
    do { if (!((a) > (b) - (eps) && (a) < (b) + (eps))) { std::printf("    断言失败: %s ≈ %s (%s:%d)\n", #a, #b, __FILE__, __LINE__); throw std::runtime_error(std::string(#a) + " ≈ " + #b); } } while (0)
