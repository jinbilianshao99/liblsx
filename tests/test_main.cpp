/**
 * @file test_main.cpp
 * @brief 测试入口：运行注册的全部用例，失败返回非零
 */
#include "test_framework.h"

int main(int argc, char* argv[]) {
    if (argc == 2 && std::string(argv[1]) == "--list") {
        for (const auto& test : lsx_test::registry())
            std::printf("%s.%s\t%s\n", test.suite.c_str(), test.name.c_str(), test.source.c_str());
        return lsx_test::registry().empty() ? 2 : 0;
    }
    std::vector<std::string> sources;
    for (int i = 1; i < argc; ++i) {
        sources.emplace_back(argv[i]);
    }
    std::printf("\n========= LIBLSX 深度测试套件 =========\n");
    return lsx_test::run_all(sources);
}
