/**
 * @file example_config.cpp
 * @brief LIBLSX Config（ConfigStore）模块使用示例
 *
 * 演示内容：
 *   1. INI 字符串解析 / 序列化（loadFromString / toString）
 *   2. 类型安全 get / set（int/double/bool/string）
 *   3. 全局变量绑定 bind（load 或 set 自动同步到变量）
 *   4. 变更回调 onChange、枚举、失败回滚与解绑
 *   5. 用只读 INIReader 交叉读取；用临时目录模拟 GPIO value 文件
 *
 * 关键点：
 *   - load 失败（文件不存在/解析出错）返回 Err 且不污染旧配置（原子加载）。
 *   - 键不区分大小写；注释用 ; 或 # 开头。
 *   - 绑定变量的生命周期必须长于 ConfigStore。
 */

#include "example_temp_file.h"

#include "Config/ConfigStore.h"
#include "Config/INIconfig/INIReader.h"
#include "Config/GpioConfig/GPIOReader.h"

#include <fstream>

#include <iostream>
#include <string>

namespace cf = LSX_LIB::Config;

// 仅在临时目录做文件级验证，不接触真实 GPIO、方向或电气状态。
static void checkSimulatedGpio()
{
    char dir[] = "/tmp/liblsx-gpio-XXXXXX";
    example::check(::mkdtemp(dir) != nullptr, "创建模拟 GPIO 目录");
    struct Cleanup {
        const char* dir;
        std::string value;
        ~Cleanup() { std::remove(value.c_str()); ::rmdir(dir); }
    } cleanup{dir, std::string(dir) + "/value"};
    {
        std::ofstream value(cleanup.value);
        value << '1';
        example::check(value.good(), "创建模拟 GPIO 状态文件");
    }
    cf::GPIOReader gpio(dir);
    example::check(!gpio.hanError() && gpio.readGPIOState(), "读取初始高电平");
    example::check(gpio.WriteGPIOState(false) && !gpio.readGPIOState(), "写入模拟低电平");
    std::ifstream stored(cleanup.value);
    char bit = '?';
    stored >> bit;
    example::check(bit == '0' && gpio.WriteGPIOState(true) && gpio.readGPIOState(),
                   "确认低电平落盘并写回高电平");
}

int main() try
{
    std::cout << "===== ConfigStore 配置模块示例 =====\n";

    int g_port = 0; // 绑定对象的生命周期覆盖 cfg。
    bool debug = false;
    std::string host;
    cf::ConfigStore cfg;

    // ---- 1) 从 INI 字符串加载 ----
    const char* ini =
        "[server]\n"
        "port = 8080\n"
        "host = 127.0.0.1\n"
        "debug = true\n"
        "\n"
        "[sensor]\n"
        "threshold = 3.75\n";
    if (auto r = cfg.loadFromString(ini); r.isErr()) {
        std::cerr << "  加载失败: " << r.error() << "\n";
        return 1;
    }

    // ---- 2) 类型安全读取 ----
    std::cout << "  port      = " << cfg.getInt("server", "port") << "\n";
    std::cout << "  host      = " << cfg.getString("server", "host") << "\n";
    std::cout << "  debug     = " << (cfg.getBool("server", "debug") ? "true" : "false") << "\n";
    std::cout << "  threshold = " << cfg.getDouble("sensor", "threshold") << "\n";

    // ---- 3) 全局变量绑定 ----
    cfg.bind("server", "port", &g_port);   // 绑定：立即同步当前值 8080
    std::cout << "  绑定后 g_port = " << g_port << "\n";

    cfg.set("server", "port", 9090);       // set 会同步到绑定变量
    std::cout << "  set(9090) 后 g_port = " << g_port << "\n";

    // ---- 4) 变更回调 ----
    int notifications = 0;
    auto id = cfg.onChange([&](const cf::ChangeEvent& e) {
        ++notifications;
        std::cout << "  [onChange] " << e.section << "." << e.key
                  << ": " << e.old_value << " -> " << e.new_value << "\n";
    });
    cfg.set("server", "host", std::string("10.0.0.1"));   // 触发回调
    cfg.set("server", "host", "10.0.0.1");  // 相同值不重复通知
    example::check(cfg.loadFromString("[server]\nport=88\nbad line\n").isErr() &&
                   cfg.get<int>("server", "port") == 9090 && g_port == 9090 && notifications == 1,
                   "解析失败时不覆盖配置、不更新绑定、不通知");
    // 直接等待取消，不要先调用非阻塞的 removeOnChange(id)。
    example::check(cfg.removeOnChangeAndWait(id), "等待变更回调结束");

    // ---- 5) 序列化回 INI 文本 ----
    std::cout << "  ---- toString() ----\n" << cfg.toString();

    // ---- 6) 文件读写 ----
    example::TemporaryFile file;
    example::check(cfg.save(file.path).isOk(), "保存 INI 文件");
    cf::INIReader reader(file.path);
    example::check(reader.ParseError() == 0 && reader.Sections().size() == 2 &&
                   reader.GetInteger("server", "port", 0) == 9090 &&
                   reader.GetBoolean("server", "debug", false) &&
                   reader.GetFloat("sensor", "threshold", 0) == 3.75f &&
                   reader.GetReal("sensor", "threshold", 0) == 3.75 &&
                   reader.Get("server", "host", "") == "10.0.0.1",
                   "用只读 INIReader 读取同一文件");
    cf::ConfigStore loaded;
    example::check(loaded.load(file.path).isOk(), "读取保存后的文件");
    example::check(loaded.getInt("SERVER", "PORT") == 9090 && loaded.getBool("server", "debug") &&
                   loaded.getDouble("sensor", "threshold") == 3.75, "类型化读取及大小写无关的查询");
    example::check(loaded.getString("server", "host") == "10.0.0.1" && g_port == 9090 &&
                   notifications == 1, "变更回调及变量绑定");
    example::check(loaded.sections().size() == 2 && loaded.hasSection("SERVER") &&
                   loaded.keys("server").size() == 3 && loaded.Get("server", "host", "") == "10.0.0.1",
                   "枚举节、键及兼容旧版 Get");
    cfg.unbind("server", "port");
    cfg.set("server", "port", 7070);
    example::check(g_port == 9090 && notifications == 1, "解绑及移除回调");
    example::check(loaded.remove("server", "port") && !loaded.has("server", "port") &&
                   loaded.getInt("server", "port", 8000) == 8000, "删除与缺省值");
    loaded.bind("server", "debug", &debug);
    loaded.bind("server", "host", &host);
    example::check(loaded.loadFromString("[server]\ndebug=off\nhost=localhost\n").isOk() &&
                   !debug && host == "localhost" && !loaded.hasSection("sensor"),
                   "重载替换旧键并同步多个绑定");
    loaded.unbindAll();
    loaded.set("server", "debug", true);
    loaded.set("server", "host", "test");
    loaded.set("sensor", "threshold", 1.25);
    example::check(!debug && host == "localhost" && loaded.get<double>("sensor", "threshold") == 1.25,
                   "批量解绑后仅配置值更新");
    loaded.set("ui", "title", "Room #1");
    cf::ConfigStore roundtrip;
    example::check(roundtrip.loadFromString(loaded.toString()).isOk() &&
                   roundtrip.getString("UI", "title") == "Room #1", "保留普通字符串中的注释符");
    loaded.clear();
    example::check(loaded.size() == 0, "清空配置");

    checkSimulatedGpio();
    return 0;
}
catch (const std::exception& error)
{
    return example::fail(error);
}
