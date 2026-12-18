# LIBLSX 工具库 ConfigStore 模块使用说明（通用读写配置）

## 先跑一个可验证的例子

**要做的事：从 INI 读取设备参数并响应变更。** 创建 ConfigStore，先 load 或 loadFromString，检查结果后用带默认值的 getter；需要同步外部变量时再 bind，退出前解除绑定和回调。

从项目根目录执行（先按[入门步骤](../README.md)配置 `build/check`；多配置生成器加 `--config Release` 和 `-C Release`）：

```sh
cmake --build build/check --target example_config lsx_tests --parallel 2
(cd build/check && ctest -V -R '^example_config$')
```

- **成功时：**能看到变更回调与重新序列化的 INI；模拟 GPIO 文件验证高、低电平，不操作真实硬件。
- **常见问题：**节与键名先经 validName 校验；键中不能含等号，等号可放在值里。GPIO 请检查 tryReadGPIOState 的返回值，不把读取失败当低电平。
- **跟着源码读：**[可执行演示](../../examples/example_config.cpp) · [模块断言](../../examples/test_config.cpp)。在 Linux x86 单配置构建中可运行 `./build/check/x86/bin/lsx_tests test_config.cpp`；其他目标路径见[平台说明](../Platforms/README.md)。

另见 [ConfigStore 测试](../../examples/test_configstore.cpp)、[可选 SQLite / HTTP / JSON / ConfigServer 指南](../Optional/README.md)。

### 先使用默认值，再绑定运行时变量

1. 用 `load(path)` 加载文件，或者用 `loadFromString(text)` 验证一段 INI。先检查返回的 `Result`。
2. 按字段类型调用 `getInt/getDouble/getBool/getString` 并为可选项提供默认值。
3. 用 `set()` 修改内存配置，调用 `save()` 写入同目录临时文件并在写入成功后替换目标文件。POSIX 下目标应当是普通文件或尚未存在。`has()/hasSection()/keys()/sections()` 可用于检查配置结构。
4. 需要在值变化时更新外部状态，可选择 `bind()` 或 `onChange()`。外部变量应保持有效，并对并发读写加锁。释放回调引用的对象前，先停写并回收写线程，或在回调外调用 removeOnChangeAndWait 并确认成功。

示例验证字符串与文件往返、类型获取、绑定/解绑、注册/移除回调、删除和清空。专项用例另覆盖旧版只读 `INIReader`、回退值、保存格式和并发读写。旧版 `ConfigServer`、`GPIOReader` 使用各自的头文件与平台依赖，`ConfigStore` 示例运行时无需 HTTP 服务或 GPIO。


## 模块概述

ConfigStore 提供**可读写的通用配置管理**，专为「程序里有一堆全局变量要用配置文件配」的场景设计。命名空间：LSX_LIB::Config。

与库里既有的 INIReader 区别：

| | INIReader（既有） | ConfigStore（v0.6.0 新增） |
|---|---|---|
| 读 | 支持 | 支持 |
| 写/保存 | 不支持 | set + save |
| 全局变量绑定 | 无 | bind(section, key, &globalVar) |
| 变更通知 | 无 | onChange 回调 |
| 错误风格 | ParseError 行号 | Result（携带错误说明） |
| 线程安全 | 无保证 | shared_mutex 读写锁 |

旧版 INIReader 保留宽松的数字转换规则。新项目建议用 ConfigStore，迁移时特别留意下面的差异（以下默认值为 -1，C 数值区域为 C）：

| INI 中的值 | INIReader | ConfigStore |
|---|---|---|
| `09` | `GetInteger` 得到 0（以 0 开头按八进制读取，遇 9 停止） | `getInt` 得到 9 |
| `8000ms` | `GetInteger` 得到 8000 | `getInt` 返回 -1 |
| `1.25s` | `GetReal` / `GetFloat` 得到 1.25 | `getDouble` / `get<float>` 返回 -1 |

旧接口只要求能读出数值前缀，缺键或没有可转换的前缀才回退。它不会替你检查尾缀或溢出，浮点还受 C 数值区域影响。迁移时先把单位移到键名里，例如把 `timeout = 8000ms` 改成 `timeout_ms = 8000`，再用 `cfg.getInt("server", "timeout_ms", 1000)` 读取。

## 快速上手：全局变量绑定（核心用法）

    #include "Config/ConfigStore.h"

    // 程序里的全局配置变量
    int         g_port  = 8080;
    bool        g_debug = false;
    std::string g_host  = "localhost";
    double      g_ratio = 1.0;

    LSX_LIB::Config::ConfigStore cfg;

    // 绑定即刻用默认值灌入变量，保证初值确定
    cfg.bind("server", "port",    &g_port,  8080);
    cfg.bind("server", "host",    &g_host,  std::string("localhost"));
    cfg.bind("debug",  "enabled", &g_debug, false);
    cfg.bind("app",    "ratio",   &g_ratio, 1.0);

    // 从文件加载：所有绑定变量自动更新
    auto r = cfg.load("/etc/myapp.ini");
    if (r.isErr()) std::cerr << r.error() << std::endl;

    // 运行时改配置：set 也会同步到绑定变量
    cfg.set("server", "port", 9090);       // g_port 立刻变成 9090
    cfg.save("/etc/myapp.ini");            // 写回文件，下次启动生效

对应 INI 文件：

    [server]
    port = 9090
    host = 10.0.0.1

    [debug]
    enabled = yes

    [app]
    ratio = 1.5

## 类型安全读写

    // 带默认值的读取（不存在或格式非法时返回默认值）
    int64_t port = cfg.getInt("server", "port", 8080);
    double  r    = cfg.getDouble("app", "ratio", 1.0);
    bool    dbg  = cfg.getBool("debug", "enabled", false);
    std::string h = cfg.getString("server", "host", "localhost");

    // 模板接口
    auto p = cfg.get<int>("server", "port");
    auto s = cfg.get<std::string>("server", "host", "default");

    // 写入（多种类型重载）
    cfg.set("server", "port", 8080);
    cfg.set("app", "ratio", 2.5);
    cfg.set("debug", "enabled", true);
    cfg.set("server", "host", std::string("1.2.3.4"));

布尔值解析：true/yes/on/1 与 false/no/off/0，大小写不敏感。整数支持十进制、0x 十六进制（0x4d2 = 1234）与负数；浮点支持科学计数法，读写和绑定均使用小数点 `.`，不随系统区域变化。请写 `1.25`，不要写 `1,25`。前导零不代表八进制，例如 09 是 9。必须匹配整个数值，超出目标类型范围、负数写无符号、带单位如 8000ms 均使用默认值。bind 在后续更新时仍沿用最初提供的默认值。

## 变更回调（运行时重载）

`load(path)` 和 `loadFromString(text)` 成功后会整体替换当前配置。新文件中省略的旧键会删除，新增、改值和删除事件会在提交完成后通知。删除事件的 `new_value` 为空字符串。仍存在的绑定键会同步到外部变量，已经删除的键保留变量最后一次同步的值。打开、读取或解析文件失败时，`load` 返回带路径的 Err，旧配置和绑定值不变，不发送变更通知。

    auto id = cfg.onChange([](const LSX_LIB::Config::ChangeEvent& e) {
        std::cout << e.section << "." << e.key << ": "
                  << e.old_value << " -> " << e.new_value << std::endl;
    });
    // 两种方式二选一。非阻塞移除允许回调自取消：
    cfg.removeOnChange(id);
    // 或在回调外直接用下面的方法替代上一行：
    // bool drained = cfg.removeOnChangeAndWait(id);

只在值真正变化时触发（重复 set 同值不通知）；remove() 删除键也会触发。常与 EventBus 组合：配置变更时广播事件给各模块。

新增空字符串键也会通知。用 `ChangeEvent::kind` 区分 `Kind::Added`、`Kind::Updated` 和 `Kind::Removed`，不要只看 new_value 是否为空。clear 是静默清空。回调在写线程、仓库锁外执行；同一回调可能被多个写线程同时调用。若某一回调抛出异常，会继续通知其余有效订阅者，最后向调用方重新抛出首个异常；**配置已提交**，区别于解析失败返回 Err。

`removeOnChange` 会跳过同一批中尚未通过检查的调用，但不等待已在途的调用。`removeOnChangeAndWait` 要直接用于仍然有效的 id；成功返回 true 才表示该回调已结束且不会再进入。在任意 ConfigStore 回调内调用或 id 无效时返回 false，不执行移除。等待时不要持有回调所需的锁。若由多个组件分别管理相同 id，先统一取消方，或改用 weak_ptr 捕获目标。

## 其它接口

| 方法 | 说明 |
|------|------|
| load(path) / save(path) | INI 文件读写，返回 Result<void> |
| loadFromString(text) / toString() | 内存解析/序列化 |
| has(section, key) / hasSection(section) | 存在性查询 |
| sections() / keys(section) | 遍历 |
| remove(section, key) / clear() | 删除 |
| size() | 配置项数量 |
| unbind(section, key) / unbindAll() | 解除变量绑定 |
| Get(section, name, default) | INIReader 风格只读别名（便于迁移旧代码） |

## 文件格式约定

- 节：[section]，键：key = value
- 注释：行首 ; 或 #；行尾注释要求分隔符前有空白（port = 8080 ; 备注）
- 节名与键名**大小写不敏感**（内部统一小写），枚举与保存按首次出现的节拼写和顺序输出。没有键的节（如单独的 `[debug]`）也会保留；删除最后一个键不会删除节。`clear()` 会清除全部节，成功重载则用新文件中的节替换原有节。
- 解析错误（无节、空节名、缺 =、不完整的转义值）返回 Err 并带行号说明。
- 值含首尾空白、换行或空白后跟注释符时，保存会自动采用扩展写法，例如 `title = @lsx:"Room #1"`，由 ConfigStore 在读取时还原。标记内支持反斜杠、双引号及换行/回车的转义。普通值的引号和路径反斜杠仍是原始文本。`@lsx:"` 是保留前缀，原有配置若以此起始，请用 set 保存一次做转义。此扩展不供旧版 INIReader 解析。

## 线程安全

std::shared_mutex 保护：多个读可并发，写独占。同一仓库中的绑定写入与解绑在写锁内串行执行。unbind 返回后，不会再有该键先前绑定的写入（须确保没有其他键绑定同一变量）。直接读写外部变量并不自动取得仓库锁；应在写入暂停时读取，或跨线程统一使用 get，不要将同一裸变量交给不同仓库并发更新。

## 常见错误用法与规避

1. **绑定变量生命周期**：bind 存的是指针，变量必须活得比 ConfigStore 久；局部变量不要绑。
2. **忘记检查 load 的 Result**：Err 时记录错误并保留原值；如果此前已成功加载配置，绑定变量保留的是上次的值，不一定是初始默认值。
3. **注释里的分号在值里**：name = a;b 不会被截断（无前置空白），符合预期；若要截断请写 a ;comment。
4. **与 INIReader 混用**：两者解析结果不共享；选一个用，或用 Get() 别名过渡。

## 名称校验与 GPIO 失败处理（0.9.0）

原文件中的 `a=b=42` 表示键 `a`，值 `b=42`，不能表示键 `a=b`。`ConfigStore::validName(section,key)` 会拒绝空名、首尾空白、嵌入的 NUL、换行或回车；键不能包含 `=` 或以 `#`、`;`、`[` 开头。`set` 和非空指针的 `bind` 在操作前抛 `std::invalid_argument`，不会写值、改绑定或发通知；读取外来配置先检查 `load` / `loadFromString` 的结果。

```cpp
#include "Config/GpioConfig/GPIOReader.h"
#include <iostream>

void reportPin(const std::string& directory) {
    LSX_LIB::Config::GPIOReader pin(directory); // 目录内应含 value
    bool high = false;
    if (!pin.tryReadGPIOState(high)) {
        std::cerr << "GPIO read failed\n";
        return;
    }
    std::cout << (high ? "HIGH" : "LOW") << '\n';
}
```

`hanError()`（旧接口的原拼写）只表示初始化结果，并不能发现后续文件丢失。旧 `readGPIOState()` 在低电平和失败时都返回 false；需要区分两者就用新接口。只接受一个 `0` 或 `1` 及两侧空白，失败时输出变量不变。模拟测试见 [test_config.cpp](../../examples/test_config.cpp)。
