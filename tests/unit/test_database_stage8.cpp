// ============================================================================
//  Тесты: Database, этап 8 (блокировки и многопользовательский режим)
//
//  Проверяют потокобезопасность автозафиксации (стресс из N потоков),
//  изоляцию незафиксированной транзакции (читатель не видит её и получает
//  таймаут блокировки), владельца транзакции и счётчики менеджера блокировок.
// ============================================================================

#include "framework.hpp"
#include "test_utils.hpp"

#include "minidb/common/result.hpp"
#include "minidb/common/status.hpp"
#include "minidb/exec/database.hpp"
#include "minidb/exec/ddl_executor.hpp"
#include "minidb/exec/query_result.hpp"
#include "minidb/sql/parser.hpp"
#include "minidb/txn/lock_manager.hpp"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <format>
#include <memory>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

using minidb::Database;
using minidb::StatusCode;
using minidb::exec::DdlResult;
using minidb::exec::InsertResult;
using minidb::exec::SelectResult;
using minidb::sql::Parser;

namespace {

/// Размер буферного пула для тестов.
constexpr std::size_t kTestPoolBytes = 8ull * 1024ull * 1024ull;

/// Разобрать и выполнить DDL.
minidb::Result<DdlResult> run_ddl(Database& db, std::string_view sql) {
    auto parsed = Parser::parse(sql);
    if (!parsed.ok()) {
        return parsed.status();
    }
    return db.execute_ddl(*parsed.value());
}

/// Разобрать и выполнить INSERT.
minidb::Result<InsertResult> run_insert(Database& db, std::string_view sql) {
    auto parsed = Parser::parse(sql);
    if (!parsed.ok()) {
        return parsed.status();
    }
    return db.execute_insert(static_cast<const minidb::sql::InsertStmt&>(*parsed.value()));
}

/// Разобрать и выполнить SELECT.
minidb::Result<SelectResult> run_select(Database& db, std::string_view sql) {
    auto parsed = Parser::parse(sql);
    if (!parsed.ok()) {
        return parsed.status();
    }
    return db.execute_select(static_cast<const minidb::sql::SelectStmt&>(*parsed.value()));
}

/// Удалить файл журнала WAL рядом с БД.
void remove_wal(const std::string& db_path) {
    std::error_code error;
    std::filesystem::remove(db_path + ".wal", error);
}

}  // namespace

/// Стресс: N потоков параллельно вставляют строки (автозафиксация).
MINIDB_TEST(database_stage8, concurrent_autocommit_inserts) {
    minidb::test::TempFile file("minidb_stage8_stress.mdb");
    auto opened = Database::open(file.path(), true, kTestPoolBytes);
    CHECK_TRUE(opened.ok());
    Database& db = *opened.value();
    CHECK_TRUE(run_ddl(db, "CREATE TABLE t (id INT PRIMARY KEY, v INT);").ok());

    constexpr int kThreads = 4;
    constexpr int kPerThread = 25;
    std::atomic<int> failures{0};

    std::vector<std::thread> workers;
    workers.reserve(kThreads);
    for (int thread = 0; thread < kThreads; ++thread) {
        workers.emplace_back([&db, &failures, thread]() {
            for (int i = 0; i < kPerThread; ++i) {
                const int id = thread * kPerThread + i;
                auto result = run_insert(
                    db, std::format("INSERT INTO t (id, v) VALUES ({}, {});", id, id));
                if (!result.ok()) {
                    failures.fetch_add(1);
                }
            }
        });
    }
    for (std::thread& worker : workers) {
        worker.join();
    }

    CHECK_EQ(failures.load(), 0);
    auto counted = run_select(db, "SELECT COUNT(*) FROM t;");
    CHECK_TRUE(counted.ok());
    CHECK_EQ(counted.value().rows[0][0].as_bigint(),
             static_cast<std::int64_t>(kThreads * kPerThread));

    remove_wal(file.path());
}

/// Незафиксированная транзакция не видна другим: читатель получает таймаут.
MINIDB_TEST(database_stage8, uncommitted_not_visible) {
    minidb::test::TempFile file("minidb_stage8_isolation.mdb");
    auto opened = Database::open(file.path(), true, kTestPoolBytes);
    CHECK_TRUE(opened.ok());
    Database& db = *opened.value();
    CHECK_TRUE(run_ddl(db, "CREATE TABLE t (id INT PRIMARY KEY);").ok());
    db.set_lock_timeout(std::chrono::milliseconds{50});

    std::atomic<bool> inserted{false};
    std::atomic<bool> may_commit{false};
    std::atomic<int> writer_code{0};

    std::thread writer([&]() {
        if (!db.begin_transaction().ok()) {
            writer_code.store(-1);
            return;
        }
        if (!run_insert(db, "INSERT INTO t (id) VALUES (1);").ok()) {
            writer_code.store(-2);
            return;
        }
        inserted.store(true);
        while (!may_commit.load()) {
            std::this_thread::sleep_for(std::chrono::milliseconds{1});
        }
        writer_code.store(db.commit_transaction().ok() ? 1 : -3);
    });

    while (!inserted.load()) {
        std::this_thread::sleep_for(std::chrono::milliseconds{1});
    }

    // Пока транзакция не зафиксирована, читатель её не видит и упирается в таймаут.
    auto blocked = run_select(db, "SELECT COUNT(*) FROM t;");
    CHECK_FALSE(blocked.ok());
    CHECK_EQ(blocked.status().code(), StatusCode::LockTimeout);

    may_commit.store(true);
    writer.join();
    CHECK_EQ(writer_code.load(), 1);

    auto visible = run_select(db, "SELECT COUNT(*) FROM t;");
    CHECK_TRUE(visible.ok());
    CHECK_EQ(visible.value().rows[0][0].as_bigint(), std::int64_t{1});

    remove_wal(file.path());
}

/// Транзакцией владеет только создавший её поток.
MINIDB_TEST(database_stage8, transaction_owner) {
    minidb::test::TempFile file("minidb_stage8_owner.mdb");
    auto opened = Database::open(file.path(), true, kTestPoolBytes);
    CHECK_TRUE(opened.ok());
    Database& db = *opened.value();
    CHECK_TRUE(run_ddl(db, "CREATE TABLE t (id INT PRIMARY KEY);").ok());

    CHECK_TRUE(db.begin_transaction().ok());
    CHECK_TRUE(db.is_transaction_owner());

    std::atomic<int> other_code{0};
    std::thread other([&]() {
        other_code.store(static_cast<int>(db.commit_transaction().code()));
    });
    other.join();

    // Другой поток не владеет транзакцией — COMMIT отклонён.
    CHECK_EQ(other_code.load(), static_cast<int>(StatusCode::NoActiveTransaction));
    CHECK_TRUE(db.is_transaction_owner());
    CHECK_TRUE(db.commit_transaction().ok());

    remove_wal(file.path());
}

/// Счётчики менеджера блокировок отражают выдачи и снятия.
MINIDB_TEST(database_stage8, lock_stats) {
    minidb::test::TempFile file("minidb_stage8_stats.mdb");
    auto opened = Database::open(file.path(), true, kTestPoolBytes);
    CHECK_TRUE(opened.ok());
    Database& db = *opened.value();
    CHECK_TRUE(run_ddl(db, "CREATE TABLE t (id INT PRIMARY KEY);").ok());
    CHECK_TRUE(run_insert(db, "INSERT INTO t (id) VALUES (1);").ok());
    CHECK_TRUE(run_select(db, "SELECT * FROM t;").ok());

    const minidb::LockStats stats = db.lock_stats();
    CHECK(stats.granted > 0);
    CHECK(stats.released > 0);

    remove_wal(file.path());
}
