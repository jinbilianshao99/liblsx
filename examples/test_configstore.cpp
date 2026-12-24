/**
 * @file test_configstore.cpp
 * @brief ConfigStore 深度测试：INI 读写/类型/绑定/回调/线程安全/边界
 */
#include "../tests/test_framework.h"
#include "example_temp_file.h"
#ifndef _WIN32
#include <unistd.h>
#endif

#include <atomic>
#include <chrono>
#include <future>
#include <limits>
#include <locale>
#include <clocale>
#include <cstdio>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

#include "Config/ConfigStore.h"

using namespace LSX_LIB::Config;

static void writeFile(const std::string& path, const std::string& content)
{
    std::ofstream f(path);
    f << content;
    f.close();
    LSX_EXPECT_TRUE(f.good());
}

LSX_TEST(ConfigStore, LoadParseAndTypedGet) {
    example::TemporaryFile file;
    writeFile(file.path,
        "[server]\n"
        "port = 8080\n"
        "host = 127.0.0.1\n"
        "; 注释行\n"
        "# 另一种注释\n"
        "[debug]\n"
        "enabled = yes\n"
        "ratio = 0.75\n");
    ConfigStore cfg;
    LSX_EXPECT_TRUE(cfg.load(file.path).isOk());
    LSX_EXPECT_EQ(cfg.getInt("server", "port", 0), std::int64_t(8080));
    LSX_EXPECT_EQ(cfg.getString("server", "host"), std::string("127.0.0.1"));
    LSX_EXPECT_EQ(cfg.getBool("debug", "enabled", false), true);
    LSX_EXPECT_NEAR(cfg.getDouble("debug", "ratio", 0.0), 0.75, 1e-9);
    LSX_EXPECT_EQ(cfg.size(), 4u);
}

LSX_TEST(ConfigStore, CaseInsensitiveSectionAndKey) {
    example::TemporaryFile file;
    writeFile(file.path, "[Server]\nPort = 9090\n");
    ConfigStore cfg;
    LSX_EXPECT_TRUE(cfg.load(file.path).isOk());
    LSX_EXPECT_EQ(cfg.getInt("server", "port", 0), std::int64_t(9090));
    LSX_EXPECT_EQ(cfg.getInt("SERVER", "PORT", 0), std::int64_t(9090));
}

LSX_TEST(ConfigStore, DefaultValuesOnMissingAndInvalid) {
    ConfigStore cfg;
    LSX_EXPECT_EQ(cfg.getString("x", "y", "fallback"), std::string("fallback"));
    LSX_EXPECT_EQ(cfg.getInt("x", "y", 42), std::int64_t(42));
    LSX_EXPECT_NEAR(cfg.getDouble("x", "y", 3.14), 3.14, 1e-9);
    LSX_EXPECT_EQ(cfg.getBool("x", "y", true), true);
    cfg.set("x", "bad_int", std::string("not_a_number"));
    LSX_EXPECT_EQ(cfg.getInt("x", "bad_int", 7), std::int64_t(7));
}

LSX_TEST(ConfigStore, BoolVariants) {
    ConfigStore cfg;
    cfg.set("s", "a", std::string("TRUE"));
    cfg.set("s", "b", std::string("Off"));
    cfg.set("s", "c", std::string("1"));
    cfg.set("s", "d", std::string("0"));
    LSX_EXPECT_EQ(cfg.getBool("s", "a", false), true);
    LSX_EXPECT_EQ(cfg.getBool("s", "b", true), false);
    LSX_EXPECT_EQ(cfg.getBool("s", "c", false), true);
    LSX_EXPECT_EQ(cfg.getBool("s", "d", true), false);
}

LSX_TEST(ConfigStore, TemplateGetSet) {
    ConfigStore cfg;
    cfg.set("s", "i", 123);
    cfg.set("s", "d", 2.5);
    cfg.set("s", "b", true);
    cfg.set("s", "str", std::string("hello"));
    LSX_EXPECT_EQ(cfg.get<int>("s", "i"), 123);
    LSX_EXPECT_NEAR(cfg.get<double>("s", "d"), 2.5, 1e-9);
    LSX_EXPECT_EQ(cfg.get<bool>("s", "b", false), true);
    LSX_EXPECT_EQ(cfg.get<std::string>("s", "str"), std::string("hello"));
    LSX_EXPECT_EQ(cfg.get<std::string>("s", "missing", "def"), std::string("def"));
}

LSX_TEST(ConfigStore, SaveRoundtrip) {
    ConfigStore cfg;
    cfg.set("server", "port", 8080);
    cfg.set("server", "host", std::string("localhost"));
    cfg.set("debug", "enabled", false);
    cfg.set("debug", "ratio", 1.25);
    example::TemporaryFile file;
    LSX_EXPECT_TRUE(cfg.save(file.path).isOk());

    ConfigStore cfg2;
    LSX_EXPECT_TRUE(cfg2.load(file.path).isOk());
    LSX_EXPECT_EQ(cfg2.getInt("server", "port"), std::int64_t(8080));
    LSX_EXPECT_EQ(cfg2.getString("server", "host"), std::string("localhost"));
    LSX_EXPECT_EQ(cfg2.getBool("debug", "enabled", true), false);
    LSX_EXPECT_NEAR(cfg2.getDouble("debug", "ratio"), 1.25, 1e-9);
}

LSX_TEST(ConfigStore, SaveProducesValidIniWithSections) {
    ConfigStore cfg;
    cfg.set("net", "ip", std::string("1.2.3.4"));
    cfg.set("app", "name", std::string("lsx"));
    std::string text = cfg.toString();
    LSX_EXPECT_TRUE(text.find("[net]") != std::string::npos);
    LSX_EXPECT_TRUE(text.find("[app]") != std::string::npos);
    LSX_EXPECT_TRUE(text.find("ip = 1.2.3.4") != std::string::npos);
}

LSX_TEST(ConfigStore, BindSyncsOnLoadAndSet) {
    int g_port = 0;
    bool g_debug = true;
    std::string g_host;
    ConfigStore cfg;
    cfg.bind("server", "port", &g_port, 80);
    LSX_EXPECT_EQ(g_port, 80);
    cfg.bind("debug", "enabled", &g_debug, false);
    LSX_EXPECT_EQ(g_debug, false);
    cfg.bind("server", "host", &g_host, std::string("default"));

    example::TemporaryFile file;
    writeFile(file.path, "[server]\nport = 9000\nhost = 10.0.0.1\n[debug]\nenabled = on\n");
    LSX_EXPECT_TRUE(cfg.load(file.path).isOk());
    LSX_EXPECT_EQ(g_port, 9000);
    LSX_EXPECT_EQ(g_debug, true);
    LSX_EXPECT_EQ(g_host, std::string("10.0.0.1"));

    cfg.set("server", "port", 7000);
    LSX_EXPECT_EQ(g_port, 7000);
}

LSX_TEST(ConfigStore, BindTypedVariables) {
    long g_long = 0;
    double g_double = 0;
    ConfigStore cfg;
    cfg.bind("n", "l", &g_long, 0L);
    cfg.bind("n", "d", &g_double, 0.0);
    cfg.set("n", "l", static_cast<std::int64_t>(1234567890));
    cfg.set("n", "d", 3.14159);
    LSX_EXPECT_EQ(g_long, 1234567890L);
    LSX_EXPECT_NEAR(g_double, 3.14159, 1e-9);
}

LSX_TEST(ConfigStore, UnbindStopsSync) {
    int g = 0;
    ConfigStore cfg;
    cfg.bind("s", "v", &g, 5);
    cfg.set("s", "v", 10);
    LSX_EXPECT_EQ(g, 10);
    cfg.unbind("s", "v");
    cfg.set("s", "v", 20);
    LSX_EXPECT_EQ(g, 10);
}

LSX_TEST(ConfigStore, ChangeCallbackFiresOnSet) {
    ConfigStore cfg;
    std::vector<ChangeEvent> events;
    auto id = cfg.onChange([&](const ChangeEvent& e) { events.push_back(e); });
    LSX_EXPECT_TRUE(id > 0u);
    cfg.set("s", "k", 1);
    cfg.set("s", "k", 1);
    cfg.set("s", "k", 2);
    LSX_EXPECT_EQ(events.size(), 2u);
    LSX_EXPECT_EQ(events[0].new_value, std::string("1"));
    LSX_EXPECT_EQ(events[1].old_value, std::string("1"));
    LSX_EXPECT_EQ(events[1].new_value, std::string("2"));
    cfg.removeOnChange(id);
    cfg.set("s", "k", 3);
    LSX_EXPECT_EQ(events.size(), 2u);
}

LSX_TEST(ConfigStore, RemoveFiresCallbackAndFailsOnMissing) {
    ConfigStore cfg;
    int fired = 0;
    cfg.onChange([&](const ChangeEvent&) { ++fired; });
    cfg.set("s", "k", 1);
    LSX_EXPECT_TRUE(cfg.remove("s", "k"));
    LSX_EXPECT_TRUE(!cfg.remove("s", "k"));
    LSX_EXPECT_EQ(fired, 2);
}

LSX_TEST(ConfigStore, QueryHelpers) {
    example::TemporaryFile file;
    writeFile(file.path, "[a]\nx = 1\ny = 2\n[b]\nz = 3\n");
    ConfigStore cfg;
    LSX_EXPECT_TRUE(cfg.load(file.path).isOk());
    LSX_EXPECT_TRUE(cfg.has("a", "x"));
    LSX_EXPECT_TRUE(!cfg.has("a", "nope"));
    LSX_EXPECT_TRUE(cfg.hasSection("a"));
    LSX_EXPECT_TRUE(cfg.hasSection("b"));
    LSX_EXPECT_EQ(cfg.sections().size(), 2u);
    LSX_EXPECT_EQ(cfg.keys("a").size(), 2u);
    cfg.clear();
    LSX_EXPECT_EQ(cfg.size(), 0u);
    LSX_EXPECT_TRUE(!cfg.has("a", "x"));
}

LSX_TEST(ConfigStore, LoadErrorsAreReported) {
    ConfigStore cfg;
    example::TemporaryFile file;
    LSX_EXPECT_TRUE(cfg.load(file.path + "/none.ini").isErr());
    LSX_EXPECT_TRUE(cfg.loadFromString("orphan_key = 1\n").isErr());
    LSX_EXPECT_TRUE(cfg.loadFromString("[]\nk = 1\n").isErr());
    LSX_EXPECT_TRUE(cfg.loadFromString("[s]\nno_equals_sign\n").isErr());
}

LSX_TEST(ConfigStore, InlineCommentsStripped) {
    example::TemporaryFile file;
    writeFile(file.path, "[s]\nport = 8080 ; 服务端口\nname = abc # 备注\n");
    ConfigStore cfg;
    LSX_EXPECT_TRUE(cfg.load(file.path).isOk());
    LSX_EXPECT_EQ(cfg.getInt("s", "port"), std::int64_t(8080));
    LSX_EXPECT_EQ(cfg.getString("s", "name"), std::string("abc"));
}

LSX_TEST(ConfigStore, HexAndNegativeIntegers) {
    example::TemporaryFile file;
    writeFile(file.path, "[s]\nhex = 0x4d2\nneg = -256\n");
    ConfigStore cfg;
    LSX_EXPECT_TRUE(cfg.load(file.path).isOk());
    LSX_EXPECT_EQ(cfg.getInt("s", "hex"), std::int64_t(1234));
    LSX_EXPECT_EQ(cfg.getInt("s", "neg"), std::int64_t(-256));
}

LSX_TEST(ConfigStore, ConcurrentReadersDuringWrites) {
    ConfigStore cfg;
    cfg.set("s", "v", 0);
    std::atomic<bool> stop{false};
    std::vector<std::thread> readers;
    for (int t = 0; t < 4; ++t)
        readers.emplace_back([&]() {
            while (!stop.load()) (void)cfg.getInt("s", "v", 0);
        });
    for (int i = 0; i < 1000; ++i) cfg.set("s", "v", static_cast<std::int64_t>(i));
    stop = true;
    for (auto& r : readers) r.join();
    LSX_EXPECT_EQ(cfg.getInt("s", "v"), std::int64_t(999));
}

LSX_TEST(ConfigStore, INIReaderCompatibleGet) {
    ConfigStore cfg;
    cfg.set("s", "k", std::string("v"));
    LSX_EXPECT_EQ(cfg.Get("s", "k", "def"), std::string("v"));
    LSX_EXPECT_EQ(cfg.Get("s", "missing", "def"), std::string("def"));
}

#ifndef _WIN32
LSX_TEST(ConfigStore, RefusesToReplaceNonRegularTarget) {
    example::TemporaryFile file;
    const std::string link = file.path + ".save-link";
    writeFile(file.path, "[server]\nport=1234\n");
    LSX_EXPECT_EQ(::symlink(file.path.c_str(), link.c_str()), 0);
    ConfigStore replacement;
    replacement.set("server", "port", 9876);
    const auto saved = replacement.save(link);
    ConfigStore original;
    const auto loaded = original.load(file.path);
    ::unlink(link.c_str());
    LSX_EXPECT_TRUE(saved.isErr() && loaded.isOk());
    LSX_EXPECT_EQ(original.getInt("server", "port"), 1234);
}
#endif

LSX_TEST(ConfigStore, DottedSectionAndDottedKeyRoundtrip) {
    ConfigStore cfg;
    cfg.set("Network.Primary", "port", 8080);
    cfg.set("Network", "primary.port", 9090);
    LSX_EXPECT_TRUE(cfg.hasSection("NETWORK.PRIMARY"));

    ConfigStore restored;
    LSX_EXPECT_TRUE(restored.loadFromString(cfg.toString()).isOk());
    LSX_EXPECT_EQ(restored.get<int>("Network.Primary", "port"), 8080);
    LSX_EXPECT_EQ(restored.get<int>("Network", "primary.port"), 9090);
    LSX_EXPECT_EQ(restored.keys("NETWORK").size(), 1u);
}

LSX_TEST(ConfigStore, LoadReplacesKeysAndNotifiesAfterCommit) {
    ConfigStore cfg;
    LSX_EXPECT_TRUE(cfg.loadFromString("[app]\nmode=old\nobsolete=yes\nsame=ok\n").isOk());
    std::vector<ChangeEvent> changes;
    cfg.onChange([&](const ChangeEvent& change) {
        LSX_EXPECT_EQ(cfg.getString("app", "mode"), std::string("new"));
        LSX_EXPECT_TRUE(!cfg.has("app", "obsolete"));
        changes.push_back(change);
    });
    LSX_EXPECT_TRUE(cfg.loadFromString("[app]\nmode=new\nsame=ok\n").isOk());
    LSX_EXPECT_EQ(changes.size(), 2u);
    LSX_EXPECT_EQ(changes.at(0).old_value, std::string("old"));
    LSX_EXPECT_EQ(changes.at(1).key, std::string("obsolete"));
    LSX_EXPECT_TRUE(changes.at(1).new_value.empty());
}

LSX_TEST(ConfigStore, UnbindAllDetachesValuesButKeepsCallbacks) {
    int port = 0;
    std::string name;
    ConfigStore cfg;
    cfg.bind("net", "port", &port, 8080);
    cfg.bind("net", "name", &name, std::string("eth0"));
    LSX_EXPECT_EQ(port, 8080);
    LSX_EXPECT_EQ(name, "eth0");
    int count = 0;
    const auto id = cfg.onChange([&](const ChangeEvent&) { ++count; });
    cfg.unbindAll();
    cfg.set("net", "port", 9000);
    cfg.set("net", "name", "wlan0");
    LSX_EXPECT_EQ(port, 8080);
    LSX_EXPECT_EQ(name, "eth0");
    LSX_EXPECT_EQ(cfg.get<int>("net", "port"), 9000);
    LSX_EXPECT_EQ(cfg.Get("net", "name", ""), "wlan0");
    LSX_EXPECT_EQ(count, 2);
    cfg.removeOnChange(id);
    cfg.set("net", "port", 9001);
    LSX_EXPECT_EQ(count, 2);
}

LSX_TEST(ConfigStore, FailedReloadPreservesBindingsAndSilencesCallbacks) {
    bool enabled = false;
    ConfigStore cfg;
    cfg.bind("log", "enabled", &enabled, true);
    int count = 0;
    cfg.onChange([&](const ChangeEvent&) { ++count; });
    LSX_EXPECT_TRUE(cfg.loadFromString("[log]\nenabled=false\ninvalid line\n").isErr());
    LSX_EXPECT_TRUE(enabled && cfg.getBool("log", "enabled"));
    LSX_EXPECT_EQ(count, 0);
    LSX_EXPECT_TRUE(cfg.loadFromString("[log]\nenabled=false\n").isOk());
    LSX_EXPECT_TRUE(!enabled && !cfg.getBool("log", "enabled"));
    LSX_EXPECT_EQ(count, 1);
}

LSX_TEST(ConfigStore, CancelSkipsSnapshotAndRejectsInCallbackWait) {
    ConfigStore cfg;
    int first = 0, later = 0;
    std::size_t self = 0, next = 0;
    self = cfg.onChange([&](const ChangeEvent&) {
        ++first;
        LSX_EXPECT_TRUE(!cfg.removeOnChangeAndWait(next));
        cfg.removeOnChange(next);
        cfg.removeOnChange(self);
    });
    next = cfg.onChange([&](const ChangeEvent&) { ++later; });
    LSX_EXPECT_TRUE(cfg.loadFromString("[s]\na=1\nb=2\n").isOk());
    LSX_EXPECT_EQ(first, 1);
    LSX_EXPECT_EQ(later, 0);
    LSX_EXPECT_TRUE(!cfg.removeOnChangeAndWait(next));
}

LSX_TEST(ConfigStore, WaitForCallbacksAndDetachBindingDuringNotification) {
    using namespace std::chrono_literals;
    int external = 0;
    ConfigStore cfg;
    cfg.bind("net", "port", &external, 8080);
    std::promise<void> entered, release;
    auto signal = entered.get_future();
    auto gate = release.get_future();
    const auto id = cfg.onChange([&](const ChangeEvent&) {
        entered.set_value();
        gate.wait_for(3s);
    });
    auto writer = std::async(std::launch::async, [&] { cfg.set("net", "port", 9000); });
    const auto state = signal.wait_for(2s);
    cfg.unbind("net", "port");
    auto remove = std::async(std::launch::async, [&] { return cfg.removeOnChangeAndWait(id); });
    const auto pending = remove.wait_for(20ms);
    release.set_value();
    writer.get();
    LSX_EXPECT_TRUE(remove.get());
    LSX_EXPECT_EQ(state,std::future_status::ready);
    LSX_EXPECT_EQ(pending,std::future_status::timeout);
    cfg.set("net", "port", 1234);
    LSX_EXPECT_EQ(external,9000);
}

LSX_TEST(ConfigStore, CallbackFailureDoesNotDropSubsequentNotifications) {
    ConfigStore cfg;
    int delivered = 0;
    const auto bad = cfg.onChange([](const ChangeEvent&){ throw 9; });
    cfg.onChange([&](const ChangeEvent&){ ++delivered; });
    bool caught = false;
    try { (void)cfg.loadFromString("[x]\na=1\nb=2\n"); } catch(int e) { caught = e == 9; }
    LSX_EXPECT_TRUE(caught);
    LSX_EXPECT_EQ(delivered,2);
    LSX_EXPECT_EQ(cfg.size(),2u);
    LSX_EXPECT_TRUE(cfg.removeOnChangeAndWait(bad));
    cfg.set("x","b",3);
    LSX_EXPECT_EQ(delivered,3);
}

LSX_TEST(ConfigStore, QuotedValuesAndSectionCaseRoundtrip) {
    ConfigStore cfg, restored;
    const std::vector<std::string> values{"", "Room #1", "a ; b", " a ", "\"abc\"",
        " line 1\r\nline 2\\\" ", "@lsx:\"literal\"", "C:\\new\\home"};
    for (std::size_t i=0; i<values.size(); ++i)
        cfg.set(i % 2 == 0 ? "UI" : "ui",std::to_string(i),values[i]);
    LSX_EXPECT_EQ(cfg.sections(), (std::vector<std::string>{"UI"}));
    LSX_EXPECT_TRUE(restored.loadFromString(cfg.toString()).isOk());
    LSX_EXPECT_EQ(restored.sections(), cfg.sections());
    LSX_EXPECT_EQ(restored.keys("uI").size(),values.size());
    for (std::size_t i=0; i<values.size(); ++i)
        LSX_EXPECT_EQ(restored.getString("UI",std::to_string(i), "missing"),values[i]);
    LSX_EXPECT_TRUE(restored.loadFromString("[Ui]\na=1\n[UI]\nb=2\n").isOk());
    LSX_EXPECT_EQ(restored.sections(),(std::vector<std::string>{"Ui"}));
    LSX_EXPECT_EQ(restored.keys("ui").size(),2u);
}

LSX_TEST(ConfigStore, StrictNumericConversionAndConsistentBindDefault) {
    int port = 0;
    ConfigStore cfg;
    cfg.set("s","port","auto");
    cfg.bind("s","port",&port,8080);
    cfg.set("s","port","auto");
    LSX_EXPECT_EQ(port,8080);
    LSX_EXPECT_TRUE(cfg.loadFromString("[s]\nport=8000ms\ncount=09\nf=1.25s\n").isOk());
    LSX_EXPECT_EQ(port,8080);
    LSX_EXPECT_EQ(cfg.getInt("s","port",7),7);
    LSX_EXPECT_EQ(cfg.getInt("s","count",7),9);
    LSX_EXPECT_EQ(cfg.getDouble("s","f",2.0),2.0);
    cfg.set("s","count",300);
    LSX_EXPECT_EQ(cfg.get<std::uint8_t>("s","count",5),5);
    cfg.set("s","count",-2);
    LSX_EXPECT_EQ(cfg.get<unsigned>("s","count",8u),8u);
    cfg.set("s","count",(std::numeric_limits<std::uint64_t>::max)());
    LSX_EXPECT_EQ(cfg.get<std::uint64_t>("s","count"),(std::numeric_limits<std::uint64_t>::max)());
    cfg.set("s","f","1e60");
    LSX_EXPECT_EQ(cfg.get<float>("s","f",2.0f),2.0f);
}

LSX_TEST(ConfigStore, EmptyValueAndClearNotificationSemantics) {
    ConfigStore cfg;
    using Kind = ChangeEvent::Kind;
    std::vector<Kind> kinds;
    cfg.onChange([&](const ChangeEvent& ev) { kinds.push_back(ev.kind); });
    cfg.set("s","a","");
    cfg.set("s","a","");
    cfg.set("s","a","x");
    cfg.set("s","a","");
    cfg.remove("s","a");
    LSX_EXPECT_TRUE(cfg.loadFromString("[s]\na=\n").isOk());
    cfg.clear();
    LSX_EXPECT_EQ(kinds,(std::vector<Kind>{Kind::Added, Kind::Updated, Kind::Updated,
                                           Kind::Removed, Kind::Added}));
}

#ifndef _WIN32
LSX_TEST(ConfigStore, ReadFailurePreservesState) {
    char dir[] = "/tmp/liblsx-test-load-XXXXXX";
    LSX_EXPECT_TRUE(::mkdtemp(dir) != nullptr);
    struct Cleanup {
        const char* dir;
        ~Cleanup() { ::rmdir(dir); }
    } cleanup{dir};
    int port = 0, notifications = 0;
    ConfigStore cfg;
    cfg.bind("server", "port", &port, 8080);
    cfg.onChange([&](const ChangeEvent&) { ++notifications; });
    const auto r = cfg.load(dir);
    LSX_EXPECT_TRUE(r.isErr() && r.error().find(dir) != std::string::npos);
    LSX_EXPECT_EQ(cfg.getInt("server", "port"), 8080);
    LSX_EXPECT_EQ(port, 8080);
    LSX_EXPECT_EQ(notifications, 0);
}
#endif

LSX_TEST(ConfigStore, FileLoadPropagatesCallbackFailureAfterCommit) {
    example::TemporaryFile file;
    writeFile(file.path, "[server]\nport=9090\n");
    ConfigStore cfg;
    cfg.onChange([](const ChangeEvent&) { throw std::ios_base::failure("callback"); });
    bool propagated = false;
    try { (void)cfg.load(file.path); }
    catch (const std::ios_base::failure&) { propagated = true; }
    LSX_EXPECT_TRUE(propagated);
    LSX_EXPECT_EQ(cfg.getInt("server", "port"), 9090);
}

LSX_TEST(ConfigStore, FloatingPointLocaleRoundTrip) {
    struct Comma : std::numpunct<char> {
        char do_decimal_point() const override { return ','; }
        std::string do_grouping() const override { return "\3"; }
        char do_thousands_sep() const override { return '.'; }
    };
    struct Restore {
        std::locale original;
        std::string originalC = std::setlocale(LC_ALL, nullptr);
        ~Restore() {
            std::locale::global(original);
            std::setlocale(LC_ALL, originalC.c_str());
        }
    } restore;
    const auto roundTrip = [] {
        double ratio = 0;
        ConfigStore cfg, restored;
        cfg.bind("s", "ratio", &ratio, 99.5);
        LSX_EXPECT_EQ(cfg.getString("s", "ratio"), "99.5");
        cfg.set("s", "ratio", 1234.25);
        LSX_EXPECT_EQ(cfg.getString("s", "ratio"), "1234.25");
        LSX_EXPECT_EQ(ratio, 1234.25);
        LSX_EXPECT_EQ(cfg.getDouble("s", "ratio", -1), 1234.25);
        example::TemporaryFile file;
        LSX_EXPECT_TRUE(cfg.save(file.path).isOk());
        LSX_EXPECT_TRUE(restored.load(file.path).isOk());
        LSX_EXPECT_EQ(restored.get<float>("s", "ratio", -1), 1234.25f);
        cfg.set("s", "ratio", "1,25");
        LSX_EXPECT_EQ(ratio, 99.5);
        LSX_EXPECT_TRUE(cfg.load(file.path).isOk());
        LSX_EXPECT_EQ(ratio, 1234.25);
    };
    std::locale::global(std::locale::classic());
    roundTrip();
    std::locale::global(std::locale(std::locale::classic(), new Comma));
    roundTrip();
    // 安装了相应区域时也覆盖 C 的 LC_NUMERIC 与 C++ 不同的情况。
    std::locale::global(std::locale::classic());
    if (std::setlocale(LC_NUMERIC, "de_DE.UTF-8")) roundTrip();
}

LSX_TEST(ConfigStore, FloatingRangeAndSyntax) {
    ConfigStore cfg;
    for (const auto* text : {"1.25s", "1,25", "inf", "-inf", "NaN", "1e5000", "1e-5000", "1e-400"}) {
        cfg.set("s", "x", text);
        LSX_EXPECT_EQ(cfg.getDouble("s", "x", -99), -99);
    }
    cfg.set("s", "x", "-1.25e+3");
    LSX_EXPECT_EQ(cfg.getDouble("s", "x", -99), -1250);
    cfg.set("s", "x", "-0e-5000");
    LSX_EXPECT_EQ(cfg.getDouble("s", "x", -99), 0);
    cfg.set("s", "x", (std::numeric_limits<double>::max)());
    LSX_EXPECT_EQ(cfg.getDouble("s", "x", -99), (std::numeric_limits<double>::max)());
}

LSX_TEST(ConfigStore, EmptySectionsPersistInOrder) {
    ConfigStore cfg, restored;
    LSX_EXPECT_TRUE(cfg.loadFromString("[Alpha]\n[Beta]\nx=2\n[gamma]\n[ALPHA]\n").isOk());
    const std::vector<std::string> expected{"Alpha", "Beta", "gamma"};
    LSX_EXPECT_EQ(cfg.sections(), expected);
    LSX_EXPECT_TRUE(restored.loadFromString(cfg.toString()).isOk());
    LSX_EXPECT_EQ(restored.sections(), expected);
    LSX_EXPECT_EQ(restored.getInt("beta", "x"), 2);
    LSX_EXPECT_TRUE(cfg.remove("beta", "x"));
    example::TemporaryFile file;
    LSX_EXPECT_TRUE(cfg.save(file.path).isOk());
    LSX_EXPECT_TRUE(restored.load(file.path).isOk());
    LSX_EXPECT_EQ(restored.sections(), expected);
    LSX_EXPECT_TRUE(restored.hasSection("Beta"));
    LSX_EXPECT_EQ(restored.size(), 0u);
}

LSX_TEST(ConfigStore, InvalidNamesNeverMutateOrNotify) {
    int bound = 23;
    int changes = 0;
    ConfigStore cfg;
    cfg.set("板卡", "端口", "a=b");
    cfg.onChange([&](const ChangeEvent&) { ++changes; });
    const auto original = cfg.toString();
    const std::vector<std::string> keys{"a=b", "", " a", "a ", "#name", ";name", "[name]",
                                        "a\nb", "a\rb", std::string("a\0b", 3)};
    for (const auto& key : keys) {
        LSX_EXPECT_TRUE(!ConfigStore::validName("s", key));
        bool rejected = false;
        try { cfg.set("s", key, 1); } catch (const std::invalid_argument&) { rejected = true; }
        LSX_EXPECT_TRUE(rejected);
        rejected = false;
        try { cfg.bind("s", key, &bound); } catch (const std::invalid_argument&) { rejected = true; }
        LSX_EXPECT_TRUE(rejected);
    }
    LSX_EXPECT_TRUE(!ConfigStore::validName(" s", "x"));
    LSX_EXPECT_TRUE(!ConfigStore::validName("s\rz", "x"));
    LSX_EXPECT_TRUE(!ConfigStore::validName("", "x"));
    LSX_EXPECT_EQ(bound, 23);
    LSX_EXPECT_EQ(changes, 0);
    LSX_EXPECT_EQ(cfg.toString(), original);
    ConfigStore restored;
    LSX_EXPECT_TRUE(restored.loadFromString(original).isOk());
    LSX_EXPECT_EQ(restored.getString("板卡", "端口"), std::string("a=b"));
}

LSX_TEST(ConfigStore, BomSectionCommentsTryGetAndLoadLimit) {
    ConfigStore cfg;
    const std::string bomIni = "\xEF\xBB\xBF[server] ; note\nport = 8080\nenabled = true\nratio = 1.5\n"
                               "bad_int = 123abc\nbad_bool = maybe\ntiny = 1e-310\nname = hello\n";
    LSX_EXPECT_TRUE(cfg.loadFromString(bomIni).isOk());
    LSX_EXPECT_TRUE(cfg.hasSection("server"));
    LSX_EXPECT_EQ(cfg.tryGet<int>("server", "port").value_or(-1), 8080);
    LSX_EXPECT_TRUE(cfg.tryGet<bool>("server", "enabled").value_or(false));
    LSX_EXPECT_EQ(cfg.tryGet<double>("server", "ratio").value_or(0.0), 1.5);
    LSX_EXPECT_EQ(cfg.tryGet<std::string>("server", "name").value_or(""), std::string("hello"));
    LSX_EXPECT_TRUE(!cfg.tryGet<int>("server", "missing").has_value());
    LSX_EXPECT_TRUE(!cfg.tryGet<int>("server", "bad_int").has_value());
    LSX_EXPECT_TRUE(!cfg.tryGet<bool>("server", "bad_bool").has_value());
    LSX_EXPECT_TRUE(cfg.getDouble("server", "tiny", 0.0) != 0.0);

    ConfigStore bad;
    LSX_EXPECT_TRUE(bad.loadFromString("[a]b\nx = 1\n").isErr());

    example::TemporaryFile file;
    LSX_EXPECT_TRUE(cfg.save(file.path).isOk());
    LSX_EXPECT_TRUE(cfg.load(file.path, 8).isErr());
    LSX_EXPECT_TRUE(cfg.load(file.path, 4096).isOk());
}

LSX_TEST(ConfigStore, SaveLongFilenamePosix) {
#ifdef _WIN32
    LSX_SKIP("POSIX NAME_MAX test");
#else
    char tmpl[] = "/tmp/liblsx-cfg-XXXXXX";
    if (!::mkdtemp(tmpl)) LSX_SKIP("Unable to create temp directory");
    const long limit = ::pathconf(tmpl, _PC_NAME_MAX);
    if (limit < 250 || limit > 65536) {
        ::rmdir(tmpl);
        LSX_SKIP("Filesystem NAME_MAX < 250");
    }
    const std::string path = std::string(tmpl) + "/" + std::string(250, 'c');
    ConfigStore cfg;
    cfg.set("app", "k", "v");
    const auto saved = cfg.save(path);
    ConfigStore loaded;
    const auto read = loaded.load(path);
    std::remove(path.c_str());
    ::rmdir(tmpl);
    LSX_EXPECT_TRUE(saved.isOk() && read.isOk());
    LSX_EXPECT_EQ(loaded.getString("app", "k"), std::string("v"));
#endif
}
