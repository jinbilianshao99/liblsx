# SQLiteDB 与 ConfigServer：可选组件和独立回归

这两个组件需要 SQLite。**不使用它们时，无须安装 SQLite、改 CMake 或更改核心库的链接选项。** ConfigServer 另使用仓库内的 HTTP、JSON 头。

## 先用 CMake 构建验证程序

默认无需 SQLite。需要这两个可选组件时，准备目标架构的 SQLite 开发头与库。HTTP 和 JSON 使用项目已有的头文件，不会自动下载任何库。不要把 x86 的 SQLite 链接到 ARM 应用。

```sh
cmake -S . -B build/opt -DCMAKE_BUILD_TYPE=Release -DENABLE_TESTS=ON -DLSX_TEST_SQLITE=ON
cmake --build build/opt --target sqlite_regression config_server_regression --parallel 2
(cd build/opt && ctest --output-on-failure -L '^optional$')
```

找不到 SQLite 时可在首次配置附加 `-DSQLite3_INCLUDE_DIR=/path/to/include -DSQLite3_LIBRARY=/path/to/libsqlite3.so`，其内容必须与目标匹配。测试成功时两条 CTest 均为 Passed。也可从 [SQLite 源码下载页](https://www.sqlite.org/download.html) 选与部署环境匹配的版本。SDK 默认不会安装仓库中的可选预编译件。

- [SQLite 断言](../../examples/optional/sqlite_regression.cpp)：临时库、数据库锁、事务回滚与提交、跨线程隔离、清表、分页、列名与删除表。
- [配置服务断言](../../examples/optional/config_server_regression.cpp)：仅回环临时端口，观察 HTTP 状态码、JSON、变更通知、端口冲突和停止行为。
- HTTP 单独集成请参考 [httplib 用法](../../Include/Http/httplib用法.md)。JSON 头为 `Http/json.hpp`，可先用 `nlohmann::json obj = {{"port", 8080}};` 与 `obj.dump()` 验证序列化；解析时先确认结构和类型，例如 `obj.contains("port") && obj["port"].is_number_integer()`。配置服务回归只覆盖本项目用到的接口，不代表第三方 HTTP/JSON 库的全部功能。

## 一次写入多行

```cpp
#include "SQL/SQLite3/SQLiteDB.h"

int main() {
    LSX_LIB::SQLiteDB db(":memory:");  // 本次进程内的临时数据库
    db.createTable("items", {"id INTEGER PRIMARY KEY AUTOINCREMENT", "name TEXT"});
    {
        LSX_LIB::SQLiteDB::Transaction tx(db);
        db.insert("items", {"name"}, {{"a"}, {"b"}});
        tx.commit();                   // 不调用则在离开作用域时回滚
    }
    auto rows = db.query("items", {"name"}, "", "id ASC", -1, 1);
    return rows.size() == 1 && rows.at(0).at(0) == "b" ? 0 : 1;
}
```

- 同一实例在事务期间只允许创建事务的线程访问。其他线程会等待提交或回滚。**先结束事务，再 join 使用同一实例的线程**，不要在事务内等待另一个线程写入成功。事务不可复制、移动或嵌套；仅创建线程可提交。提交失败须重试或让对象析构，不要继续当作已提交。
- 每次调用只保护本次 SQL 操作。多次操作要么一起成功、要么一起回滚时，显式创建上面的事务。另一个连接被锁住时，读操作可抛出 `SQLiteDB::Error`，用 `code()` 判断 `SQLITE_BUSY` 等错误，不能当作空表。常规异常仍可按 `std::runtime_error` 捕获。
- `clearTable` 同时清空数据和该表已有的自增记录，可参与外层事务。`limit=-1, offset=1` 表示跳过第一行，不限制其余行数；分页应指定稳定排序。
- `updateAffected` 和 `removeAffected` 返回本次 SQL 直接影响的行数，不统计级联或触发器；旧的 `update` 和 `remove` 仍可使用。列定义、条件和排序是 SQL 片段，不可直接传入外部输入。

## 本机配置服务

```cpp
#include "Config/ConfigServer/ConfigServer.h"

int main() {
    LSX_LIB::Config::ConfigServer server(":memory:", ".", 3000);
    server.initialize();
    return server.run() ? 0 : 1;
}
```

`run()` 现在默认仅监听 `127.0.0.1`，在成功绑定后打印实际端口，再阻塞处理请求。看到监听提示后，可在同机浏览器打开 `http://127.0.0.1:3000/`。若端口被占用，函数返回 `false`，请更换可用端口并新建实例。默认路由无鉴权；仅在已配置访问控制的可信环境中才考虑 `runOn("指定的本地 IP")`，不要直接暴露到公网。

后台运行可传入端口 `0` 由系统分配。控制线程应同时检查启动线程的返回结果，并设定等待上限；`listeningPort()` 非零表示已开始服务。结束时先调用 `stop()`，等待运行线程退出后再销毁对象。完整示例见 [config_server_regression.cpp](../../examples/optional/config_server_regression.cpp)。

更新和删除不存在的 ID 会返回 HTTP 404，不设置新通知。`hasNewData()` 会读取并清除布尔标志；多次成功变更可能合并为一次通知，不是计数器。

## 在 Linux 单独验证

在项目根目录运行，需要支持 C++17 的编译器、线程库、SQLite 开发头和匹配的库。测试仅使用内存库、临时文件和 IPv4 回环临时端口；不会读取现有数据库。

```sh
set -e
out="$(mktemp -d)"
for test in sqlite_regression config_server_regression; do
    g++ -std=c++17 -IInclude -pthread "examples/optional/$test.cpp" -lsqlite3 -o "$out/$test"
    timeout 20s "$out/$test"
done
```

成功时依次可看到 SQL-01 至 SQL-05、CFGS-01 和 CFGS-02 的 `passed`。无法监听回环时请在允许本地回环的环境重新验证服务用例，不要改成通配地址。文件锁用例按 SQLite 默认回滚日志模式验证，不能据此推断 WAL 模式同样阻塞读取。
