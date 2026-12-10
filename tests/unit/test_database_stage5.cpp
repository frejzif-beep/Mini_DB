// ============================================================================
//  Тесты: Database, этап 5 (B+Tree-индексы)
//
//  Проверяют авто-индекс PRIMARY KEY, проверку уникальности, CREATE/DROP
//  INDEX и сохранение индексов после перезапуска.
// ============================================================================

#include "framework.hpp"
#include "test_utils.hpp"

#include "minidb/catalog/catalog.hpp"
#include "minidb/common/result.hpp"
#include "minidb/common/status.hpp"
#include "minidb/exec/database.hpp"
#include "minidb/exec/ddl_executor.hpp"
#include "minidb/exec/query_result.hpp"
#include "minidb/sql/parser.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>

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

/// Открыть временную БД.
struct Fixture {
    minidb::test::TempFile file;
    std::unique_ptr<Database> db;

    explicit Fixture(std::string_view name) : file(std::string{name}) {
        auto opened = Database::open(file.path(), true, kTestPoolBytes);
        CHECK_TRUE(opened.ok());
        db = std::move(opened).value();
    }
};

}  // namespace

/// PRIMARY KEY создаёт уникальный индекс, и поиск по нему работает.
MINIDB_TEST(database_stage5, primary_key_index) {
    Fixture fixture("minidb_stage5_pk.mdb");
    CHECK_TRUE(run_ddl(*fixture.db, "CREATE TABLE t (id INT PRIMARY KEY, name VARCHAR(20));").ok());

    const minidb::TableInfo* table = fixture.db->catalog().find_table("t").value();
    CHECK_EQ(table->indexes.size(), std::size_t{1});
    CHECK_TRUE(table->indexes.front().unique);
    CHECK_EQ(table->indexes.front().column, std::string{"id"});

    CHECK_TRUE(run_insert(*fixture.db, "INSERT INTO t VALUES (1, 'a'), (2, 'b'), (3, 'c');").ok());

    auto selected = run_select(*fixture.db, "SELECT name FROM t WHERE id = 2;");
    CHECK_TRUE(selected.ok());
    CHECK_EQ(selected.value().rows.size(), std::size_t{1});
    CHECK_EQ(selected.value().rows[0][0].as_varchar(), std::string{"b"});
}

/// Повтор PRIMARY KEY отклоняется.
MINIDB_TEST(database_stage5, primary_key_unique) {
    Fixture fixture("minidb_stage5_unique.mdb");
    CHECK_TRUE(run_ddl(*fixture.db, "CREATE TABLE t (id INT PRIMARY KEY);").ok());
    CHECK_TRUE(run_insert(*fixture.db, "INSERT INTO t VALUES (1);").ok());

    const auto duplicate = run_insert(*fixture.db, "INSERT INTO t VALUES (1);");
    CHECK_FALSE(duplicate.ok());
    CHECK_EQ(duplicate.status().code(), StatusCode::UniqueConstraintViolation);

    const auto in_batch = run_insert(*fixture.db, "INSERT INTO t VALUES (2), (2);");
    CHECK_FALSE(in_batch.ok());
    CHECK_EQ(in_batch.status().code(), StatusCode::UniqueConstraintViolation);
}

/// CREATE INDEX на существующей таблице и DROP INDEX.
MINIDB_TEST(database_stage5, create_and_drop_index) {
    Fixture fixture("minidb_stage5_create.mdb");
    CHECK_TRUE(run_ddl(*fixture.db, "CREATE TABLE items (id INT, name VARCHAR(20));").ok());
    CHECK_TRUE(run_insert(*fixture.db, "INSERT INTO items VALUES (1, 'alpha'), (2, 'beta'), "
                                       "(3, 'gamma');")
                   .ok());

    CHECK_TRUE(run_ddl(*fixture.db, "CREATE INDEX idx_items_name ON items (name);").ok());
    CHECK_TRUE(fixture.db->catalog().find_index("items", "name") != nullptr);

    auto selected = run_select(*fixture.db, "SELECT id FROM items WHERE name = 'beta';");
    CHECK_TRUE(selected.ok());
    CHECK_EQ(selected.value().rows.size(), std::size_t{1});
    CHECK_EQ(selected.value().rows[0][0].as_int(), std::int32_t{2});

    CHECK_TRUE(run_ddl(*fixture.db, "DROP INDEX idx_items_name;").ok());
    CHECK_TRUE(fixture.db->catalog().find_index("items", "name") == nullptr);

    auto after = run_select(*fixture.db, "SELECT id FROM items WHERE name = 'beta';");
    CHECK_TRUE(after.ok());
    CHECK_EQ(after.value().rows.size(), std::size_t{1});
}

/// Уникальный индекс не создаётся при дубликатах в данных.
MINIDB_TEST(database_stage5, unique_index_rejects_duplicates) {
    Fixture fixture("minidb_stage5_unique_index.mdb");
    CHECK_TRUE(run_ddl(*fixture.db, "CREATE TABLE items (id INT, name VARCHAR(20));").ok());
    CHECK_TRUE(run_insert(*fixture.db, "INSERT INTO items VALUES (1, 'same'), (2, 'same');").ok());

    const auto created = run_ddl(*fixture.db, "CREATE UNIQUE INDEX idx_items_name ON items (name);");
    CHECK_FALSE(created.ok());
    CHECK_EQ(created.status().code(), StatusCode::UniqueConstraintViolation);
    CHECK_TRUE(fixture.db->catalog().find_index("items", "name") == nullptr);
}

/// Индекс и его корень сохраняются после перезапуска.
MINIDB_TEST(database_stage5, index_persists) {
    minidb::test::TempFile file("minidb_stage5_persist.mdb");
    {
        auto opened = Database::open(file.path(), true, kTestPoolBytes);
        CHECK_TRUE(opened.ok());
        Database& db = *opened.value();
        CHECK_TRUE(run_ddl(db, "CREATE TABLE t (id INT PRIMARY KEY, name VARCHAR(20));").ok());
        CHECK_TRUE(run_insert(db, "INSERT INTO t VALUES (1, 'a'), (2, 'b');").ok());
        CHECK_TRUE(db.flush().ok());
    }

    auto reopened = Database::open(file.path(), false, kTestPoolBytes);
    CHECK_TRUE(reopened.ok());
    Database& db = *reopened.value();

    auto selected = run_select(db, "SELECT name FROM t WHERE id = 2;");
    CHECK_TRUE(selected.ok());
    CHECK_EQ(selected.value().rows.size(), std::size_t{1});
    CHECK_EQ(selected.value().rows[0][0].as_varchar(), std::string{"b"});

    const auto duplicate = run_insert(db, "INSERT INTO t VALUES (2, 'x');");
    CHECK_FALSE(duplicate.ok());
    CHECK_EQ(duplicate.status().code(), StatusCode::UniqueConstraintViolation);
}
