// ============================================================================
//  Тесты: Database, этап 7 (транзакции, WAL и восстановление)
//
//  Проверяют BEGIN/COMMIT/ROLLBACK, откат незафиксированной транзакции при
//  «сбое» (закрытие с активной транзакцией), сохранение зафиксированных данных,
//  CHECKPOINT, ошибки переходов и запрет DDL внутри транзакции.
// ============================================================================

#include "framework.hpp"
#include "test_utils.hpp"

#include "minidb/common/result.hpp"
#include "minidb/common/status.hpp"
#include "minidb/exec/database.hpp"
#include "minidb/exec/ddl_executor.hpp"
#include "minidb/exec/query_result.hpp"
#include "minidb/sql/parser.hpp"
#include "minidb/txn/transaction_manager.hpp"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>

using minidb::Database;
using minidb::StatusCode;
using minidb::TransactionState;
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

/// COMMIT сохраняет изменения и переживает перезапуск.
MINIDB_TEST(database_stage7, commit_persists) {
    minidb::test::TempFile file("minidb_stage7_commit.mdb");

    {
        auto opened = Database::open(file.path(), true, kTestPoolBytes);
        CHECK_TRUE(opened.ok());
        Database& db = *opened.value();
        CHECK_TRUE(run_ddl(db, "CREATE TABLE t (id INT PRIMARY KEY, name VARCHAR(20));").ok());

        CHECK_TRUE(db.begin_transaction().ok());
        CHECK_TRUE(db.transaction_active());
        CHECK(db.transaction_state() == TransactionState::Active);
        CHECK_TRUE(run_insert(db, "INSERT INTO t (id, name) VALUES (1, 'a'), (2, 'b');").ok());
        CHECK_TRUE(db.commit_transaction().ok());
        CHECK_FALSE(db.transaction_active());
        CHECK(db.transaction_state() == TransactionState::Committed);
    }
    remove_wal(file.path());

    {
        auto opened = Database::open(file.path(), false, kTestPoolBytes);
        CHECK_TRUE(opened.ok());
        auto counted = run_select(*opened.value(), "SELECT COUNT(*) FROM t;");
        CHECK_TRUE(counted.ok());
        CHECK_EQ(counted.value().rows[0][0].as_bigint(), std::int64_t{2});
    }
    remove_wal(file.path());
}

/// ROLLBACK возвращает состояние до транзакции.
MINIDB_TEST(database_stage7, rollback_discards) {
    minidb::test::TempFile file("minidb_stage7_rollback.mdb");

    auto opened = Database::open(file.path(), true, kTestPoolBytes);
    CHECK_TRUE(opened.ok());
    Database& db = *opened.value();
    CHECK_TRUE(run_ddl(db, "CREATE TABLE t (id INT PRIMARY KEY, name VARCHAR(20));").ok());
    CHECK_TRUE(run_insert(db, "INSERT INTO t (id, name) VALUES (1, 'base');").ok());

    CHECK_TRUE(db.begin_transaction().ok());
    CHECK_TRUE(run_insert(db, "INSERT INTO t (id, name) VALUES (2, 'temp');").ok());
    CHECK_TRUE(db.rollback_transaction().ok());
    CHECK(db.transaction_state() == TransactionState::Aborted);

    auto counted = run_select(db, "SELECT COUNT(*) FROM t;");
    CHECK_TRUE(counted.ok());
    CHECK_EQ(counted.value().rows[0][0].as_bigint(), std::int64_t{1});

    auto rows = run_select(db, "SELECT name FROM t WHERE id = 1;");
    CHECK_TRUE(rows.ok());
    CHECK_EQ(rows.value().rows[0][0].as_varchar(), std::string{"base"});

    remove_wal(file.path());
}

/// Сбой с активной транзакцией: незафиксированное откатывается при старте.
MINIDB_TEST(database_stage7, crash_undoes_uncommitted) {
    minidb::test::TempFile file("minidb_stage7_crash.mdb");

    {
        auto opened = Database::open(file.path(), true, kTestPoolBytes);
        CHECK_TRUE(opened.ok());
        Database& db = *opened.value();
        CHECK_TRUE(run_ddl(db, "CREATE TABLE t (id INT PRIMARY KEY, name VARCHAR(20));").ok());
        CHECK_TRUE(run_insert(db, "INSERT INTO t (id, name) VALUES (1, 'base');").ok());

        CHECK_TRUE(db.begin_transaction().ok());
        CHECK_TRUE(run_insert(db, "INSERT INTO t (id, name) VALUES (2, 'lost');").ok());
        // Активная транзакция при разрушении объекта = имитация сбоя.
    }

    {
        auto opened = Database::open(file.path(), false, kTestPoolBytes);
        CHECK_TRUE(opened.ok());
        auto counted = run_select(*opened.value(), "SELECT COUNT(*) FROM t;");
        CHECK_TRUE(counted.ok());
        CHECK_EQ(counted.value().rows[0][0].as_bigint(), std::int64_t{1});

        auto rows = run_select(*opened.value(), "SELECT id FROM t ORDER BY id;");
        CHECK_TRUE(rows.ok());
        CHECK_EQ(rows.value().rows.size(), std::size_t{1});
        CHECK_EQ(rows.value().rows[0][0].as_int(), 1);
    }
    remove_wal(file.path());
}

/// CHECKPOINT сбрасывает страницы и очищает журнал.
MINIDB_TEST(database_stage7, checkpoint_clears_wal) {
    minidb::test::TempFile file("minidb_stage7_checkpoint.mdb");

    auto opened = Database::open(file.path(), true, kTestPoolBytes);
    CHECK_TRUE(opened.ok());
    Database& db = *opened.value();
    CHECK_TRUE(run_ddl(db, "CREATE TABLE t (id INT PRIMARY KEY);").ok());

    CHECK_TRUE(db.begin_transaction().ok());
    CHECK_TRUE(run_insert(db, "INSERT INTO t (id) VALUES (1), (2);").ok());
    CHECK_TRUE(db.commit_transaction().ok());
    CHECK_TRUE(db.checkpoint().ok());

    std::error_code error;
    const auto size = std::filesystem::file_size(file.path() + ".wal", error);
    CHECK_FALSE(error);
    CHECK_EQ(size, std::uintmax_t{0});

    auto counted = run_select(db, "SELECT COUNT(*) FROM t;");
    CHECK_TRUE(counted.ok());
    CHECK_EQ(counted.value().rows[0][0].as_bigint(), std::int64_t{2});

    remove_wal(file.path());
}

/// Ошибки переходов и запрет DDL внутри транзакции.
MINIDB_TEST(database_stage7, transaction_errors) {
    minidb::test::TempFile file("minidb_stage7_errors.mdb");

    auto opened = Database::open(file.path(), true, kTestPoolBytes);
    CHECK_TRUE(opened.ok());
    Database& db = *opened.value();

    CHECK_EQ(db.commit_transaction().code(), StatusCode::NoActiveTransaction);
    CHECK_EQ(db.rollback_transaction().code(), StatusCode::NoActiveTransaction);

    CHECK_TRUE(db.begin_transaction().ok());
    CHECK_EQ(db.begin_transaction().code(), StatusCode::TransactionAlreadyActive);
    CHECK_EQ(db.checkpoint().code(), StatusCode::TransactionAlreadyActive);

    auto ddl = run_ddl(db, "CREATE TABLE t (id INT PRIMARY KEY);");
    CHECK_FALSE(ddl.ok());
    CHECK_EQ(ddl.status().code(), StatusCode::NotImplemented);

    CHECK_TRUE(db.rollback_transaction().ok());
    CHECK_FALSE(db.transaction_active());

    // После отката DDL снова разрешён.
    CHECK_TRUE(run_ddl(db, "CREATE TABLE t (id INT PRIMARY KEY);").ok());

    remove_wal(file.path());
}
