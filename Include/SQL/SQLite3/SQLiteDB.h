/**
 * @file SQLiteDB.h
 * @brief 线程安全的SQLite数据库操作类，封装了SQLite的常用功能。
 * @author 连思鑫
 * @date 2025-1-22 (优化: 2025-06-09, 修复事务嵌套: 2025-07-04)
 *
 * @details
 * 该类封装了SQLite数据库的常用操作，包括连接/关闭数据库、创建表、删除表、清空表、
 * 插入数据、删除数据、更新数据、查询数据、检查表是否存在以及获取列名。
 *
 * 通过在所有公共数据库操作方法中加入 `std::recursive_mutex`，此类实现了线程安全，
 * 允许单个SQLiteDB实例在多线程环境下被安全地共享和使用。
 *
 * 事务由创建线程独占，其他线程等待其提交或回滚。插入和更新值使用预编译参数；
 * 列定义、condition 与 orderBy 是 SQL 片段，只能由可信代码提供。
 *
 * @example
 * 以下是一个详细的使用示例，展示了SQLiteDB类的主要功能和推荐用法：
 * @code
 * #include <iostream>
 * #include <vector>
 * #include <string>
 * #include <stdexcept>
 * #include <thread> // 用于多线程示例
 * #include "SQLiteDB.h" // 确保包含您的SQLiteDB头文件
 *
 * // 在多线程环境中共享同一个数据库连接对象
 * void thread_task(LSX_LIB::SQLiteDB& db, int thread_id) {
 * try {
 * std::string name = "User_T" + std::to_string(thread_id);
 * std::string age = std::to_string(20 + thread_id);
 * db.insert("users", {"name", "age"}, {{name, age}});
 * std::cout << "线程 " << thread_id << " 插入数据成功。" << std::endl;
 * } catch (const std::exception& e) {
 * std::cerr << "线程 " << thread_id << " 操作失败: " << e.what() << std::endl;
 * }
 * }
 *
 * int main() {
 * try {
 * // 1. 数据库连接与初始化
 * // 尝试打开或创建一个名为 "example.db" 的SQLite数据库文件。
 * LSX_LIB::SQLiteDB db("example.db");
 *
 * // 2. 表存在性检查与创建
 * if (!db.tableExists("users")) {
 * std::cout << "创建表 'users'..." << std::endl;
 * db.createTable("users", {"id INTEGER PRIMARY KEY AUTOINCREMENT", "name TEXT NOT NULL", "age INTEGER"});
 * } else {
 * std::cout << "表 'users' 已存在。" << std::endl;
 * db.clearTable("users"); // 清空表以便演示
 * }
 *
 * // 3. 插入数据（支持批量插入）
 * std::cout << "插入数据..." << std::endl;
 * db.insert("users", {"name", "age"}, {{"Alice", "30"}, {"Bob", "25"}, {"Charlie", "22"}});
 *
 * // 4. 查询数据
 * std::cout << "查询年龄大于25的用户，并按年龄降序排列:" << std::endl;
 * auto result = db.query("users", {"name", "age"}, "age > 25", "age DESC");
 * for (const auto& row : result) {
 * std::cout << row[0] << " " << row[1] << std::endl;
 * }
 *
 * // 5. 更新数据
 * std::cout << "更新 Alice 的年龄为 31..." << std::endl;
 * db.update("users", {"age"}, {"31"}, "name = 'Alice'");
 *
 * // 6. 获取列名
 * std::cout << "表 'users' 的列名:" << std::endl;
 * std::vector<std::string> columnNames = db.getColumnNames("users");
 * for (const auto& colName : columnNames) {
 * std::cout << colName << " ";
 * }
 * std::cout << std::endl << std::endl;
 *
 * // 7. 使用事务批量操作
 * std::cout << "使用事务插入更多数据..." << std::endl;
 * {
 * LSX_LIB::SQLiteDB::Transaction transaction(db); // 开启事务
 * db.insert("users", {"name", "age"}, {{"David", "28"}, {"Eve", "24"}});
 * transaction.commit(); // 显式提交事务
 * } // transaction 对象在此处析构，如果未调用commit()将自动回滚
 *
 * // 8. 多线程安全测试
 * std::cout << "启动多线程测试..." << std::endl;
 * std::vector<std::thread> threads;
 * for (int i = 0; i < 5; ++i) {
 * threads.emplace_back(thread_task, std::ref(db), i);
 * }
 * for (auto& t : threads) {
 * if (t.joinable()) {
 * t.join();
 * }
 * }
 * std::cout << "多线程测试完成。" << std::endl << std::endl;
 *
 * // 9. 查询所有数据以验证变更
 * std::cout << "查询 'users' 表中的所有数据:" << std::endl;
 * result = db.query("users", {}, "", "id ASC");
 * for (const auto& row : result) {
 * for (const auto& col : row) {
 * std::cout << col << "\t";
 * }
 * std::cout << std::endl;
 * }
 *
 * } catch (const std::exception& e) {
 * std::cerr << "发生错误: " << e.what() << std::endl;
 * return 1;
 * }
 *
 * std::cout << "\n数据库操作成功完成。" << std::endl;
 * return 0;
 * }
 * @endcode
 */
#ifndef LSX_LIB_SQLITEDB_H
#define LSX_LIB_SQLITEDB_H

#include <sqlite3.h> // SQLite C API
#include <iostream>  // 用于控制台输出
#include <string>    // 用于字符串操作
#include <vector>    // 用于动态数组
#include <cctype>
#include <climits>
#include <stdexcept> // 用于标准异常
#include <mutex>     // 用于线程互斥锁
#include <memory>
#include <condition_variable>

// 添加命名空间，防止类名冲突，提高代码组织性
namespace LSX_LIB
{
    /**
     * @class SQLiteDB
     * @brief 线程安全的SQLite数据库操作类，封装了常用的数据库功能。
     *
     * @details
     * 该类封装了SQLite数据库的常用操作，包括创建表、删除表、清空表、
     * 插入数据、删除数据、更新数据、查询数据、检查表是否存在以及获取列名。
     *
     * 通过递归互斥锁（`std::recursive_mutex`）和 SQLite 的 `SQLITE_OPEN_FULLMUTEX` 模式，
     * 确保所有数据库操作的线程安全。
     * 支持RAII风格的事务管理，确保数据操作的原子性。
     * 所有涉及预编译语句的操作都采用 RAII 方式管理 `sqlite3_stmt` 句柄，避免资源泄露。
     */
    class SQLiteDB {
        struct Connection {
            sqlite3* handle = nullptr;
            std::recursive_mutex mutex;
            std::condition_variable_any ready;
            std::shared_ptr<const int> owner;
            bool failed = false;

            ~Connection() {
                if (handle) sqlite3_close_v2(handle);
            }
        };

    public:
        /// 保留原始 SQLite 返回码，兼容既有 std::runtime_error 处理。
        class Error : public std::runtime_error {
        public:
            Error(int rc, const char* operation, const char* message)
                : std::runtime_error(std::string(operation) + " (SQLite " + std::to_string(rc) +
                                     "): " + message), code_(rc) {}
            int code() const noexcept { return code_; }
        private:
            int code_;
        };

        /**
         * @brief 构造函数，打开或创建数据库文件，并初始化数据库连接。
         *
         * @param dbName 数据库文件名（例如 "my_database.db"）。
         * @throws std::runtime_error 如果无法打开或创建数据库。
         */
        explicit SQLiteDB(const std::string& dbName) : dbName_(dbName) {
            // 在构造函数开始时加锁，虽然在对象首次构造时多线程访问的风险较低，
            // 但提供了一致的互斥保护，特别是当构造过程中可能调用其他私有方法时。
            std::lock_guard<std::recursive_mutex> lock(state_->mutex);

            // 以读写、创建模式打开数据库，并启用 SQLITE_OPEN_FULLMUTEX。
            // SQLITE_OPEN_FULLMUTEX 标志指示 SQLite 库在内部启用最强的线程安全模式，
            // 使得单个数据库连接可以在多个线程之间安全共享，配合外部的 std::recursive_mutex
            // 提供双重保障，确保应用层和库层面的线程安全。
            int rc = sqlite3_open_v2(dbName.c_str(), &state_->handle,
                                      SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX, nullptr);
            if (rc != SQLITE_OK) {
                // 如果打开失败，获取错误消息，并确保关闭可能的半开连接。
                std::string errMsg = state_->handle ? sqlite3_errmsg(state_->handle) : "无法打开数据库";
                if (state_->handle) sqlite3_close(state_->handle); // 确保在抛出异常前关闭句柄
                state_->handle = nullptr; // 将句柄置空
                throw Error(rc, "open", errMsg.c_str());
            }

            // 数据库成功打开后，立即启用外键约束。
            // 外键约束在 SQLite 中默认是关闭的，需要显式开启以维护数据引用完整性。
            // executeSQL 内部会再次加锁，但由于 state_->mutex 是递归的，这不会造成死锁。
            executeSQL("PRAGMA foreign_keys = ON;");
        }

        // 未结束的事务仍持有连接，最后一个持有者负责关闭。
        ~SQLiteDB() = default;
        SQLiteDB(const SQLiteDB&) = delete;
        SQLiteDB& operator=(const SQLiteDB&) = delete;

        /**
         * @brief 检查指定名称的表是否存在于数据库中。
         *
         * @param tableName 要检查的表名。
         * @return bool 如果表存在返回 true，否则返回 false。
         * @throws std::runtime_error 如果数据库连接无效或查询失败。
         */
        bool tableExists(const std::string& tableName) {
            auto lock = acquire();

            // 查询 sqlite_master 表以检查表是否存在。使用 ? 占位符进行参数绑定，防止 SQL 注入。
            std::string sql = "SELECT name FROM sqlite_master WHERE type='table' AND name=?;";
            auto stmt = prepare(sql, "tableExists.prepare");
            if (tableName.size() > static_cast<std::size_t>(INT_MAX))
                throw std::length_error("tableName exceeds INT_MAX");
            check(sqlite3_bind_text(stmt.get(), 1, tableName.data(), static_cast<int>(tableName.size()),
                                    SQLITE_TRANSIENT), "tableExists.bind");
            const int rc = sqlite3_step(stmt.get());
            if (rc != SQLITE_ROW && rc != SQLITE_DONE) fail(rc, "tableExists.step");
            return rc == SQLITE_ROW;
        }

        /**
         * @brief 创建一个新表。如果同名表已存在，则不会重复创建（使用 IF NOT EXISTS）。
         *
         * @param tableName 要创建的表名。
         * @param columns 一个字符串向量，每个字符串代表一列的定义（例如："id INTEGER PRIMARY KEY AUTOINCREMENT"）。
         * @throws std::runtime_error 如果数据库连接无效或创建表失败。
         */
        void createTable(const std::string& tableName, const std::vector<std::string>& columns) {
            auto lock = acquire();

            // 构建 CREATE TABLE IF NOT EXISTS 语句，使用 escapeIdentifier 转义表名。
            std::string sql = "CREATE TABLE IF NOT EXISTS " + escapeIdentifier(tableName) + " (";
            for (size_t i = 0; i < columns.size(); ++i) {
                sql += columns[i]; // 列定义通常由代码提供，假设是安全的。
                if (i < columns.size() - 1) {
                    sql += ", ";
                }
            }
            sql += ");";

            executeSQL(sql); // 执行 SQL 语句
        }

        /**
         * @brief 删除指定名称的表。如果表不存在，此操作不会报错（使用 IF EXISTS）。
         *
         * @param tableName 要删除的表名。
         * @throws std::runtime_error 如果数据库连接无效或删除表失败。
         */
        void dropTable(const std::string& tableName) {
            auto lock = acquire();
            // 构建 DROP TABLE IF EXISTS 语句，使用 escapeIdentifier 转义表名。
            std::string sql = "DROP TABLE IF EXISTS " + escapeIdentifier(tableName) + ";";
            executeSQL(sql); // 执行 SQL 语句
        }

        /**
         * @brief 清空指定表中的所有数据行，并重置其自增序列（如果存在）。
         *
         * @param tableName 要清空的表名。
         * @throws std::runtime_error 如果数据库连接无效或清空操作失败。
         */
        void clearTable(const std::string& tableName) {
            auto lock = acquire();
            // SAVEPOINT 既可独立使用，也可嵌入调用者已有的事务。
            executeSQL("SAVEPOINT lsx_clear_table;");
            try {
                executeSQL("DELETE FROM " + escapeIdentifier(tableName) + ";");
                if (tableExists("sqlite_sequence")) {
                    executeSQL("DELETE FROM sqlite_sequence WHERE name = '" +
                               escapeString(tableName) + "' COLLATE NOCASE;");
                }
                executeSQL("RELEASE lsx_clear_table;");
            } catch (...) {
                // 只回滚本次操作；若 SQLite 已回滚整个事务，不能再释放保存点。
                if (!sqlite3_get_autocommit(state_->handle) &&
                    sqlite3_exec(state_->handle, "ROLLBACK TO lsx_clear_table; RELEASE lsx_clear_table;",
                                 nullptr, nullptr, nullptr) != SQLITE_OK) {
                    state_->failed = true;
                }
                throw;
            }
        }

        /**
         * @brief 获取指定表的列名。
         *
         * @param tableName 要获取列名的表名。
         * @return std::vector<std::string> 包含列名的向量。
         * @throws std::runtime_error 如果数据库连接无效或无法获取列信息。
         */
        std::vector<std::string> getColumnNames(const std::string& tableName) {
            auto lock = acquire();
            std::vector<std::string> columnNames;
            // PRAGMA table_info(table_name) 返回表的结构信息，其中 'name' 列（索引为1）是列名。
            std::string sql = "PRAGMA table_info(" + escapeIdentifier(tableName) + ");";

            auto result = executeQuery(sql); // 执行查询
            for(const auto& row : result) {
                // PRAGMA table_info 的结果集中，列名位于第二列（索引为 1）
                if (row.size() > 1) {
                    columnNames.push_back(row[1]);
                }
            }
            return columnNames;
        }

        /**
         * @brief 插入数据（支持批量插入）。使用预编译语句以提高性能和安全性。
         * @note 此方法不再内部管理事务，而是依赖于外部的 `SQLiteDB::Transaction` 对象进行事务控制。
         * 这意味着如果您要进行批量插入并确保原子性，请在外部将其封装在 `SQLiteDB::Transaction` 块中。
         *
         * @param tableName 表名。
         * @param columns 要插入的列名列表。
         * @param values 要插入的值，每个内层 vector 代表一行数据。
         * @throws std::invalid_argument 如果列数和值数不匹配。
         * @throws std::runtime_error 如果数据库连接无效或插入失败。
         */
        void insert(const std::string& tableName, const std::vector<std::string>& columns, const std::vector<std::vector<std::string>>& values) {
            auto lock = acquire();
            if (columns.empty() || values.empty()) {
                return; // 没有数据或列定义，直接返回
            }

            // 构建 SQL 语句的列名和占位符部分
            std::string columnsSql = "(";
            std::string placeholders = "(";
            for (size_t i = 0; i < columns.size(); ++i) {
                columnsSql += escapeIdentifier(columns[i]);
                placeholders += "?"; // 使用 '?' 作为参数占位符，这是防止 SQL 注入的关键
                if (i < columns.size() - 1) {
                    columnsSql += ", ";
                    placeholders += ", ";
                }
            }
            columnsSql += ")";
            placeholders += ")";
            std::string sql = "INSERT INTO " + escapeIdentifier(tableName) + " " + columnsSql + " VALUES " + placeholders + ";";

            for (const auto& rowValues : values) {
                if (rowValues.size() != columns.size()) {
                    throw std::invalid_argument("插入数据时，某行的值的数量与列的数量不匹配。");
                }
            }
            auto stmt = prepare(sql, "insert.prepare");
            for (const auto& rowValues : values) {
                for (size_t i = 0; i < rowValues.size(); ++i) {
                    if (rowValues[i].size() > static_cast<std::size_t>(INT_MAX))
                        throw std::length_error("insert value exceeds INT_MAX");
                    check(sqlite3_bind_text(stmt.get(), static_cast<int>(i + 1), rowValues[i].data(),
                                            static_cast<int>(rowValues[i].size()), SQLITE_TRANSIENT), "insert.bind");
                }
                const int rc = sqlite3_step(stmt.get());
                if (rc != SQLITE_DONE) fail(rc, "insert.step");
                check(sqlite3_reset(stmt.get()), "insert.reset");
                check(sqlite3_clear_bindings(stmt.get()), "insert.clear");
            }
        }

        /**
         * @brief 删除数据。
         *
         * @param tableName 表名。
         * @param condition 删除条件，例如 "age < 30"。如果为空，则删除所有数据。
         * @throws std::runtime_error 如果数据库连接无效或删除失败。
         * @warning `condition` 参数是直接拼接到SQL语句中的，请确保其内容是安全的，以避免SQL注入。
         */
        void remove(const std::string& tableName, const std::string& condition = "") {
            removeAffected(tableName, condition);
        }

        /// 删除并在释放连接锁前返回此语句直接影响的行数（不含触发器）。仅允许单条 SQL 语句。
        int removeAffected(const std::string& tableName, const std::string& condition = "") {
            auto lock = acquire();
            std::string sql = "DELETE FROM " + escapeIdentifier(tableName);
            if (!condition.empty()) {
                sql += " WHERE " + condition; // 条件字符串由用户提供，需自行确保安全性。
            }
            sql += ";";
            sqlite3_stmt* raw = nullptr;
            const char* tail = nullptr;
            check(sqlite3_prepare_v2(state_->handle, sql.c_str(), -1, &raw, &tail), "remove.prepare");
            Statement stmt(raw, sqlite3_finalize);
            if (tail) {
                while (*tail && std::isspace(static_cast<unsigned char>(*tail))) ++tail;
                if (*tail != '\0')
                    throw std::invalid_argument("removeAffected only permits a single SQL statement");
            }
            const int rc = sqlite3_step(stmt.get());
            if (rc != SQLITE_DONE) fail(rc, "remove.step");
            return sqlite3_changes(state_->handle);
        }

        /**
         * @brief 更新数据。使用预编译语句和参数绑定以保证安全。
         *
         * @param tableName 表名。
         * @param columns 要更新的列名列表。
         * @param values 对应的新值列表。
         * @param condition 更新条件，例如 "id = 5"。
         * @throws std::invalid_argument 如果列数和值数不匹配。
         * @throws std::runtime_error 如果数据库连接无效或更新失败。
         * @warning `condition` 参数是直接拼接到SQL语句中的，请确保其内容是安全的，以避免SQL注入。
         */
        void update(const std::string& tableName, const std::vector<std::string>& columns, const std::vector<std::string>& values, const std::string& condition) {
            updateAffected(tableName, columns, values, condition);
        }

        /// 更新并在释放连接锁前返回此语句直接影响的行数（不含触发器）。
        int updateAffected(const std::string& tableName, const std::vector<std::string>& columns,
                           const std::vector<std::string>& values, const std::string& condition) {
            auto lock = acquire();
            if (columns.empty() || values.empty()) {
                return 0; // 未执行语句时不能复用上一次的行数
            }
            if (columns.size() != values.size()) {
                throw std::invalid_argument("更新数据时，列的数量与值的数量必须匹配。");
            }

            // 构建 UPDATE 语句，使用 ? 占位符进行参数绑定。
            std::string sql = "UPDATE " + escapeIdentifier(tableName) + " SET ";
            for (size_t i = 0; i < columns.size(); ++i) {
                sql += escapeIdentifier(columns[i]) + " = ?";
                if (i < columns.size() - 1) {
                    sql += ", ";
                }
            }
            if (!condition.empty()) {
                sql += " WHERE " + condition; // 条件字符串由用户提供，需自行确保安全性。
            }
            sql += ";";

            auto stmt = prepare(sql, "update.prepare");
            for (size_t i = 0; i < values.size(); ++i) {
                if (values[i].size() > static_cast<std::size_t>(INT_MAX))
                    throw std::length_error("update value exceeds INT_MAX");
                check(sqlite3_bind_text(stmt.get(), static_cast<int>(i + 1), values[i].data(),
                                        static_cast<int>(values[i].size()), SQLITE_TRANSIENT), "update.bind");
            }
            const int rc = sqlite3_step(stmt.get());
            if (rc != SQLITE_DONE) fail(rc, "update.step");
            return sqlite3_changes(state_->handle);
        }

        /**
         * @brief 查询数据。
         *
         * @param tableName 表名。
         * @param columns 要查询的列名列表。如果为空，则查询所有列（SELECT *）。
         * @param condition 查询条件，例如 "age > 25"。
         * @param orderBy 排序条件，例如 "name ASC, age DESC"。
         * @param limit 查询结果的最大行数。-1表示无限制。
         * @param offset 查询结果的偏移量。-1表示无偏移。
         * @return std::vector<std::vector<std::string>> 查询结果。每行是一个字符串向量。
         * @throws std::runtime_error 如果数据库连接无效或查询失败。
         * @warning `condition` 和 `orderBy` 参数是直接拼接到SQL语句中的，请确保其内容是安全的，以避免SQL注入。
         */
        std::vector<std::vector<std::string>> query(const std::string& tableName, const std::vector<std::string>& columns = {}, const std::string& condition = "", const std::string& orderBy = "", int limit = -1, int offset = -1) {
            auto lock = acquire();

            // 构建 SELECT 语句。
            std::string sql = "SELECT ";
            if (columns.empty()) {
                sql += "*"; // 查询所有列
            } else {
                for (size_t i = 0; i < columns.size(); ++i) {
                    sql += escapeIdentifier(columns[i]); // 转义列名
                    if (i < columns.size() - 1) {
                        sql += ", ";
                    }
                }
            }
            sql += " FROM " + escapeIdentifier(tableName); // 转义表名
            if (!condition.empty()) {
                sql += " WHERE " + condition; // 条件字符串由用户提供，需自行确保安全性。
            }
            if (!orderBy.empty()) {
                sql += " ORDER BY " + orderBy; // 排序条件由用户提供，需自行确保安全性。
            }
            if (limit >= 0 || offset >= 0) {
                sql += " LIMIT " + std::to_string(limit >= 0 ? limit : -1); // 限制返回行数
            }
            if (offset >= 0) {
                sql += " OFFSET " + std::to_string(offset); // 设置偏移量
            }
            sql += ";";

            return executeQuery(sql); // 执行查询并返回结果
        }

        /**
         * @class Transaction
         * @brief 事务上下文管理器类，用于通过RAII原则管理数据库事务。
         *
         * @details
         * 在构造时自动开始一个 **EXCLUSIVE** 事务（`BEGIN EXCLUSIVE TRANSACTION;`）。
         * 如果 `Transaction` 对象在 `commit()` 未被显式调用的情况下析构，
         * 则会自动回滚事务（`ROLLBACK;`）。
         * 同实例其他线程会等待；请先结束事务，再等待需要该连接的线程。
         * 事务不可复制、移动或嵌套，仅限创建线程提交。连接可安全存活至事务对象析构。
         */
        class Transaction {
        public:
            /**
             * @brief 构造函数，开始一个数据库事务。
             * @param db SQLiteDB对象的引用。
             * @throws std::runtime_error 如果数据库连接无效，无法开始事务。
             */
            explicit Transaction(SQLiteDB& db) : state_(db.state_) {
                auto lock = db.acquire();
                if (state_->owner) throw std::logic_error("Nested transaction on the same connection.");
                // 先分配身份令牌；BEGIN 成功后只进行不会抛异常的赋值。
                const auto& token = threadToken();
                db.executeSQL("BEGIN EXCLUSIVE TRANSACTION;");
                state_->owner = token;
            }

            // 不跨调用持有 mutex；即使在其他线程销毁，也只释放当前线程取得的锁。
            ~Transaction() noexcept {
                std::lock_guard<std::recursive_mutex> lock(state_->mutex);
                if (committed_) return;
                if (!sqlite3_get_autocommit(state_->handle)) {
                    sqlite3_exec(state_->handle, "ROLLBACK;", nullptr, nullptr, nullptr);
                    // 若回滚失败且仍在事务中，不能把该连接交给下个调用者。
                    if (!sqlite3_get_autocommit(state_->handle)) state_->failed = true;
                }
                release();
            }

            /// 仅创建事务的线程可提交。提交失败保留独占权，直到重试成功或析构回滚。
            void commit() {
                std::lock_guard<std::recursive_mutex> lock(state_->mutex);
                if (committed_) return;
                if (state_->owner != threadToken()) throw std::logic_error("Not the transaction owner.");
                if (state_->failed) throw std::runtime_error("Cannot commit after rollback failure.");
                int rc = sqlite3_exec(state_->handle, "COMMIT;", nullptr, nullptr, nullptr);
                if (rc != SQLITE_OK) throw Error(rc, "COMMIT", sqlite3_errmsg(state_->handle));
                committed_ = true;
                release();
            }

            Transaction(const Transaction&) = delete;
            Transaction& operator=(const Transaction&) = delete;
            Transaction(Transaction&&) = delete;
            Transaction& operator=(Transaction&&) = delete;

        private:
            void release() noexcept {
                state_->owner.reset();
                state_->ready.notify_all();
            }
            std::shared_ptr<Connection> state_;
            bool committed_ = false;
        };

    private:
        std::string dbName_;
        std::shared_ptr<Connection> state_ = std::make_shared<Connection>();

        // 线程退出后其 thread::id 可能被复用，持有令牌则可区分新旧线程。
        static const std::shared_ptr<const int>& threadToken() {
            static thread_local const auto token = std::make_shared<const int>(0);
            return token;
        }

        std::unique_lock<std::recursive_mutex> acquire() {
            std::unique_lock<std::recursive_mutex> lock(state_->mutex);
            state_->ready.wait(lock, [this] { return !state_->owner || state_->owner == threadToken(); });
            if (!state_->handle || state_->failed)
                throw std::runtime_error("Database connection is closed or unusable.");
            if (state_->owner && sqlite3_get_autocommit(state_->handle))
                throw std::runtime_error("Transaction was rolled back by SQLite.");
            return lock;
        }

        using Statement = std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)>;
        Statement prepare(const std::string& sql, const char* operation) {
            sqlite3_stmt* raw = nullptr;
            check(sqlite3_prepare_v2(state_->handle, sql.c_str(), -1, &raw, nullptr), operation);
            return Statement(raw, sqlite3_finalize);
        }

        [[noreturn]] void fail(int rc, const char* operation) const {
            throw Error(rc, operation, sqlite3_errmsg(state_->handle));
        }
        void check(int rc, const char* operation) const {
            if (rc != SQLITE_OK) fail(rc, operation);
        }

        /**
         * @brief 私有辅助函数：执行没有返回结果的 SQL 语句（例如 DDL、DML 操作）。
         *
         * @details
         * 此函数内部会获取 `state_->mutex` 锁，确保线程安全。
         *
         * @param sql 要执行的 SQL 语句字符串。
         * @throws std::runtime_error 如果数据库连接无效或 SQL 执行失败。
         */
        void executeSQL(const std::string& sql) {
            // 获取互斥锁，确保在执行 SQL 时只有一个线程可以访问数据库句柄。
            std::lock_guard<std::recursive_mutex> lock(state_->mutex);
            // 防御性检查：确保数据库连接在操作前是开放和有效的。
            if (!state_->handle) {
                throw std::runtime_error("Database connection is closed. (SQL: " + sql + ")");
            }

            char* errMsg = nullptr; // 用于存储 SQLite 错误消息
            // 执行 SQL 语句。nullptr 表示不提供回调函数和回调参数。
            int rc = sqlite3_exec(state_->handle, sql.c_str(), nullptr, nullptr, &errMsg);
            if (rc != SQLITE_OK) {
                std::string error = "SQL执行错误: " + std::string(errMsg ? errMsg : "未知错误") + " (SQL: " + sql + ")";
                sqlite3_free(errMsg); // 释放由 sqlite3_exec 分配的错误消息内存
                throw Error(rc, "executeSQL", error.c_str());
            }
        }

        /**
         * @brief 私有辅助函数：执行有返回结果的查询 SQL 语句（SELECT 操作）。
         *
         * @details
         * 此函数内部会获取 `state_->mutex` 锁，确保线程安全。
         * 它会预编译 SQL 语句，逐步获取结果，并在完成或发生错误时正确终结语句。
         *
         * @param sql 查询 SQL 语句字符串。
         * @return std::vector<std::vector<std::string>> 查询结果，每行是一个字符串向量。
         * @throws std::runtime_error 如果数据库连接无效或查询失败。
         */
        std::vector<std::vector<std::string>> executeQuery(const std::string& sql) {
            // 获取互斥锁，确保在执行查询时只有一个线程可以访问数据库句柄。
            std::lock_guard<std::recursive_mutex> lock(state_->mutex);
            // 防御性检查：确保数据库连接在操作前是开放和有效的。
            if (!state_->handle) {
                throw std::runtime_error("Database connection is closed. (SQL: " + sql + ")");
            }

            auto stmt = prepare(sql, "query.prepare");
            std::vector<std::vector<std::string>> result;
            const int colCount = sqlite3_column_count(stmt.get());
            int rc;
            while ((rc = sqlite3_step(stmt.get())) == SQLITE_ROW) {
                result.emplace_back();
                auto& row = result.back();
                row.reserve(colCount);
                for (int i = 0; i < colCount; ++i) {
                    const auto* text = sqlite3_column_text(stmt.get(), i);
                    if (!text && sqlite3_errcode(state_->handle) == SQLITE_NOMEM)
                        fail(SQLITE_NOMEM, "query.column");
                    const int bytes = text ? sqlite3_column_bytes(stmt.get(), i) : 0;
                    row.emplace_back(text ? std::string(reinterpret_cast<const char*>(text), static_cast<std::size_t>(bytes))
                                          : std::string{});
                }
            }
            if (rc != SQLITE_DONE) fail(rc, "query.step");
            return result;
        }

        /**
         * @brief 转义 SQL 字符串字面量，用于拼接值以防止 SQL 注入。
         *
         * @details
         * 将字符串中的所有单引号 `'` 替换为双单引号 `''`。
         * **推荐优先使用参数绑定（即 SQL 语句中的 `?` 占位符）**，此函数仅作为备用或在特殊情况下使用。
         *
         * @param str 要转义的原始字符串。
         * @return std::string 转义后的字符串，可安全地插入到 SQL 语句的单引号字符串中。
         */
        std::string escapeString(const std::string& str) const {
            std::string escapedStr;
            escapedStr.reserve(str.length() + str.length() / 10); // 预估转义后长度，减少重新分配
            for (char c : str) {
                if (c == '\'') {
                    escapedStr += "''"; // 双单引号转义
                } else {
                    escapedStr += c;
                }
            }
            return escapedStr;
        }

        /**
         * @brief 转义 SQL 标识符（如表名、列名），允许使用关键字或特殊字符作为名称。
         *
         * @details
         * 将标识符用双引号 `"` 包围，并将其中的双引号 `"` 转义为两个双引号 `""`。
         *
         * @param identifier 要转义的原始标识符。
         * @return std::string 转义后的标识符，已用双引号包围，可安全地用于 SQL 语句。
         */
        std::string escapeIdentifier(const std::string& identifier) const {
            std::string escapedIdentifier = "\""; // 以双引号开始
            escapedIdentifier.reserve(identifier.length() + identifier.length() / 10 + 2); // 预留空间
            for (char c : identifier) {
                if (c == '"') {
                    escapedIdentifier += "\"\""; // 双引号转义
                } else {
                    escapedIdentifier += c;
                }
            }
            escapedIdentifier += "\""; // 以双引号结束
            return escapedIdentifier;
        }
    };
} // namespace LSX_LIB

#endif // LSX_LIB_SQLITEDB_H