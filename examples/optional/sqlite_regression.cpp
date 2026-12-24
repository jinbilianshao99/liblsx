// Independent C++17 fixture. Not part of the dependency-free core build.
#include "SQL/SQLite3/SQLiteDB.h"
#include <chrono>
#include <cstdlib>
#include <future>
#include <type_traits>
#include "../example_temp_file.h"

using DB = LSX_LIB::SQLiteDB;
using Tx = DB::Transaction;
using namespace std::chrono_literals;
static_assert(!std::is_move_constructible<Tx>::value && !std::is_copy_constructible<Tx>::value, "unique guard");
static_assert(!std::is_copy_constructible<DB>::value, "unique wrapper");

#define REQUIRE(x) do { if (!(x)) throw std::runtime_error(#x); } while (false)

using TemporaryDB = example::TemporaryFile;

template<class E, class Action>
static void expect(Action action) {
    try { action(); }
    catch (const E&) { return; }
    throw std::runtime_error("missing exception");
}

// SQL-01: don't wait for the writer to finish while holding the transaction.
static void isolation(bool commit) {
    DB db(":memory:");
    db.createTable("t", {"v TEXT"});
    std::promise<void> started;
    std::future<void> writer;
    {
        Tx tx(db);
        db.insert("t", {"v"}, {{"first"}});
        expect<std::logic_error>([&] { Tx nested(db); });
        writer = std::async(std::launch::async, [&] {
            started.set_value();
            db.insert("t", {"v"}, {{"second"}});
        });
        REQUIRE(started.get_future().wait_for(3s) == std::future_status::ready);
        REQUIRE(writer.wait_for(60ms) == std::future_status::timeout);
        REQUIRE(db.query("t").size() == 1);
        if (commit) {
            tx.commit();
            REQUIRE(writer.wait_for(3s) == std::future_status::ready);
            tx.commit(); // idempotent, must not release another transaction
        }
    }
    REQUIRE(writer.wait_for(3s) == std::future_status::ready);
    writer.get();
    const auto rows = db.query("t", {}, "", "rowid");
    REQUIRE(rows.size() == (commit ? 2u : 1u));
    REQUIRE(rows.back().at(0) == "second");
}

static void guardLifetime() {
    TemporaryDB file;
    std::unique_ptr<Tx> tx;
    {
        DB db(file.path);
        db.createTable("t", {"v TEXT"});
        tx.reset(new Tx(db));
        db.insert("t", {"v"}, {{"discard"}});
    }
    auto cleanup = std::async(std::launch::async, [guard = std::move(tx)]() mutable {
        expect<std::logic_error>([&] { guard->commit(); });
        guard.reset(); // a different thread may safely destroy a heap guard
    });
    REQUIRE(cleanup.wait_for(3s) == std::future_status::ready);
    cleanup.get();
    DB db(file.path);
    REQUIRE(db.query("t").empty());

    db.createTable("keys", {"k TEXT UNIQUE ON CONFLICT ROLLBACK"});
    {
        Tx guard(db);
        expect<std::runtime_error>([&] { db.insert("keys", {"k"}, {{"A"}, {"A"}}); });
        // An automatic rollback must not turn the next write into an independent commit.
        expect<std::runtime_error>([&] { db.insert("keys", {"k"}, {{"B"}}); });
    }
    REQUIRE(db.query("keys").empty());
}

// SQL-02: lock errors must survive statement cleanup, not masquerade as no rows.
template<class Action>
static void expectBusy(Action action) {
    try { action(); }
    catch (const DB::Error& e) {
        REQUIRE(e.code() == SQLITE_BUSY || e.code() == SQLITE_LOCKED);
        return;
    }
    throw std::runtime_error("read was not reported busy");
}

static void readConflict() {
    TemporaryDB file;
    DB a(file.path), b(file.path);
    a.createTable("t", {"v TEXT"});
    a.insert("t", {"v"}, {{"record"}});
    REQUIRE(b.tableExists("t") && b.query("t").size() == 1);
    {
        Tx tx(a);
        expectBusy([&] { b.tableExists("t"); });
        expectBusy([&] { b.query("t"); });
    }
    REQUIRE(b.tableExists("t") && b.query("t").size() == 1);
    REQUIRE(!b.tableExists("missing") && b.query("t", {}, "0").empty());
}

// SQL-03: atomic standalone and nested clear, including a failed deferred FK check.
static void clearTable() {
    DB db(":memory:");
    db.createTable("plain", {"v TEXT"});
    db.insert("plain", {"v"}, {{"x"}, {"y"}});
    db.clearTable("plain");
    REQUIRE(db.query("plain").empty() && !db.tableExists("sqlite_sequence"));

    db.createTable("autoid", {"id INTEGER PRIMARY KEY AUTOINCREMENT", "v TEXT"});
    db.insert("autoid", {"v"}, {{"x"}, {"y"}});
    {
        Tx tx(db);
        db.clearTable("AUTOID");
        db.insert("autoid", {"v"}, {{"new"}});
        REQUIRE(db.query("autoid")[0][0] == "1");
    }
    db.insert("autoid", {"v"}, {{"z"}});
    REQUIRE(db.query("autoid", {}, "", "id").back()[0] == "3");
    db.createTable("child", {"parent INTEGER REFERENCES autoid(id) DEFERRABLE INITIALLY DEFERRED"});
    db.insert("child", {"parent"}, {{"3"}});
    expect<std::runtime_error>([&] { db.clearTable("autoid"); });
    REQUIRE(db.query("autoid").size() == 3);
    // Failed COMMIT also keeps ownership until the guard rolls back.
    {
        Tx tx(db);
        db.clearTable("autoid");
        expect<DB::Error>([&] { tx.commit(); });
    }
    REQUIRE(db.query("autoid").size() == 3);
    db.clearTable("child");
    db.clearTable("autoid");
    db.insert("autoid", {"v"}, {{"a"}});
    REQUIRE(db.query("autoid").at(0).at(0) == "1");
}

static void pagination() {
    DB db(":memory:");
    db.createTable("t", {"v INTEGER"});
    db.insert("t", {"v"}, {{"1"}, {"2"}, {"3"}});
    const auto rows = db.query("t", {}, "", "v", -1, 1);
    REQUIRE(rows.size() == 2 && rows.at(0).at(0) == "2");
    REQUIRE(db.query("t", {}, "", "v", 1, 1).at(0).at(0) == "2");
    REQUIRE(db.query("t", {}, "", "v", 0, 0).empty());
    REQUIRE(db.query("t", {}, "", "v", -1, 3).empty());
}

static void affectedRows() {
    DB db(":memory:");
    db.createTable("t", {"v TEXT"});
    db.insert("t", {"v"}, {{"x"}});
    REQUIRE(db.updateAffected("t", {"v"}, {"y"}, "v='x'") == 1);
    REQUIRE(db.updateAffected("t", {}, {}, "") == 0);
    auto remove = [&] { return db.removeAffected("t", "v='y'"); };
    auto first = std::async(std::launch::async, remove);
    auto second = std::async(std::launch::async, remove);
    REQUIRE(first.get() + second.get() == 1);
    REQUIRE(db.updateAffected("t", {"v"}, {"z"}, "v='y'") == 0);
    db.update("t", {"v"}, {"z"}, "v='y'");
    db.remove("t");
}

static void schemaLifecycle() {
    DB db(":memory:");
    REQUIRE(!db.tableExists("samples"));
    db.createTable("samples", {"id INTEGER PRIMARY KEY", "volts REAL", "unit TEXT"});
    REQUIRE(db.tableExists("samples"));
    REQUIRE(db.getColumnNames("samples") == std::vector<std::string>({"id", "volts", "unit"}));
    db.insert("samples", {"volts", "unit"}, {{"3.3", "V"}});
    REQUIRE(db.query("samples", {"unit"}).at(0).at(0) == "V");
    db.dropTable("samples");
    REQUIRE(!db.tableExists("samples"));
    db.dropTable("samples"); // 幂等
}

int main() {
    std::cout << "SQLite " << sqlite3_libversion() << std::endl;
    isolation(false);
    isolation(true);
    guardLifetime();
    std::cout << "SQL-01 passed\n";
    readConflict();
    std::cout << "SQL-02 passed\n";
    clearTable();
    std::cout << "SQL-03 passed\n";
    pagination();
    std::cout << "SQL-04 passed\n";
    schemaLifecycle();
    std::cout << "SQL-05 passed\n";
    affectedRows();
    std::cout << "CFGS-02 mutation counts passed\n";

    {
        DB db(":memory:");
        db.createTable("blob", {"k TEXT", "v TEXT"});
        const std::string withNul("ab\0cd", 5);
        db.insert("blob", {"k", "v"}, {{"k1", withNul}});
        const auto rows = db.query("blob", {"v"});
        REQUIRE(rows.size() == 1 && rows[0][0].size() == 5 && rows[0][0] == withNul);

        bool mismatch = false;
        try { db.insert("blob", {"k", "v"}, {{"k2", "ok"}, {"only_one"}}); }
        catch (const std::invalid_argument&) { mismatch = true; }
        REQUIRE(mismatch);
        REQUIRE(db.query("blob").size() == 1);

        // Multi-statement condition rejected by removeAffected.
        bool multi = false;
        try { db.removeAffected("blob", "1=0; DROP TABLE blob"); }
        catch (const std::invalid_argument&) { multi = true; }
        REQUIRE(multi && db.tableExists("blob"));
    }
    {
        TemporaryDB file;
        DB a(file.path), b(file.path);
        a.createTable("l", {"v TEXT"});
        Tx tx(a);
        a.insert("l", {"v"}, {{"x"}});
        expectBusy([&] { b.createTable("l2", {"v TEXT"}); });
    }
    std::cout << "SQL-06 NUL round-trip, batch precheck, single-statement delete & executeSQL error code passed\n";
}
