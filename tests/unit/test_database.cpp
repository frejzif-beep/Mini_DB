// ============================================================================
//  Тесты: Database (сквозные сценарии)
//
//  Проверяют DDL + INSERT + SELECT на реальном файле, DEFAULT и NOT NULL,
//  COUNT, ошибки, а также сохранение таблиц и строк после перезапуска.
// ============================================================================

#include "framework.hpp"
#include "test_utils.hpp"

#include "minidb/common/status.hpp"
#include "minidb/exec/database.hpp"
#include "minidb/exec/ddl_executor.hpp"
#include "minidb/exec/query_result.hpp"
#include "minidb/sql/parser.hpp"

#include <memory>
#include <string>
#include <string_view>
#include <vector>

using minidb::Database;
using minidb::StatusCode;
using minidb::exec::DdlResult;
using minidb::exec::InsertResult;
using minidb::exec::SelectResult;
using minidb::sql::Parser;

namespace {

/// Размер буферного пула для тестов.
constexpr std::size_t kTestPoolBytes = 4ull * 1024ull * 1024ull;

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

}  // namespace

/// DDL, INSERT с DEFAULT, SELECT * и COUNT.
MINIDB_TEST(database, create_insert_select) {
    minidb::test::TempFile file("minidb_db_basic.mdb");
    auto opened = Database::open(file.path(), true, kTestPoolBytes);
    CHECK_TRUE(opened.ok());
    Database& db = *opened.value();

    CHECK_TRUE(run_ddl(db, "CREATE TABLE users (id INT PRIMARY KEY, name VARCHAR(20) NOT NULL, "
                           "age INT DEFAULT 18);")
                   .ok());
    auto inserted = run_insert(db, "INSERT INTO users (id, name) VALUES (1, 'Анна'), (2, 'Борис');");
    CHECK_TRUE(inserted.ok());
    CHECK_EQ(inserted.value().rows_inserted, std::size_t{2});

    auto selected = run_select(db, "SELECT * FROM users;");
    CHECK_TRUE(selected.ok());
    CHECK_EQ(selected.value().headers.size(), std::size_t{3});
    CHECK_EQ(selected.value().rows.size(), std::size_t{2});
    CHECK_EQ(selected.value().rows[0][0].as_int(), std::int32_t{1});
    CHECK_EQ(selected.value().rows[0][1].as_varchar(), std::string{"Анна"});
    CHECK_EQ(selected.value().rows[0][2].as_int(), std::int32_t{18});

    auto counted = run_select(db, "SELECT COUNT(*) FROM users;");
    CHECK_TRUE(counted.ok());
    CHECK_EQ(counted.value().headers[0], std::string{"COUNT(*)"});
    CHECK_EQ(counted.value().rows[0][0].as_bigint(), std::int64_t{2});
}

/// Строки и таблицы переживают закрытие и повторное открытие.
MINIDB_TEST(database, persists_after_reopen) {
    minidb::test::TempFile file("minidb_db_reopen.mdb");

    {
        auto opened = Database::open(file.path(), true, kTestPoolBytes);
        CHECK_TRUE(opened.ok());
        Database& db = *opened.value();
        CHECK_TRUE(run_ddl(db, "CREATE TABLE t (id INT PRIMARY KEY, name VARCHAR(10));").ok());
        CHECK_TRUE(run_insert(db, "INSERT INTO t VALUES (1, 'a'), (2, 'b'), (3, 'c');").ok());
    }

    {
        auto opened = Database::open(file.path(), false, kTestPoolBytes);
        CHECK_TRUE(opened.ok());
        Database& db = *opened.value();
        CHECK_EQ(db.catalog().table_count(), std::size_t{1});

        auto counted = run_select(db, "SELECT COUNT(*) FROM t;");
        CHECK_TRUE(counted.ok());
        CHECK_EQ(counted.value().rows[0][0].as_bigint(), std::int64_t{3});

        auto selected = run_select(db, "SELECT * FROM t;");
        CHECK_TRUE(selected.ok());
        CHECK_EQ(selected.value().rows.size(), std::size_t{3});
        CHECK_EQ(selected.value().rows[2][1].as_varchar(), std::string{"c"});
    }
}

/// DROP TABLE сохраняется в каталоге.
MINIDB_TEST(database, drop_table_persists) {
    minidb::test::TempFile file("minidb_db_drop.mdb");

    {
        auto opened = Database::open(file.path(), true, kTestPoolBytes);
        CHECK_TRUE(opened.ok());
        Database& db = *opened.value();
        CHECK_TRUE(run_ddl(db, "CREATE TABLE t (id INT PRIMARY KEY);").ok());
        CHECK_TRUE(run_ddl(db, "DROP TABLE t;").ok());
        CHECK_EQ(db.catalog().table_count(), std::size_t{0});
    }

    {
        auto opened = Database::open(file.path(), false, kTestPoolBytes);
        CHECK_TRUE(opened.ok());
        CHECK_EQ(opened.value()->catalog().table_count(), std::size_t{0});
    }
}

/// NOT NULL, неизвестная колонка и неподходящий тип дают понятные ошибки.
MINIDB_TEST(database, insert_errors) {
    minidb::test::TempFile file("minidb_db_errors.mdb");
    auto opened = Database::open(file.path(), true, kTestPoolBytes);
    CHECK_TRUE(opened.ok());
    Database& db = *opened.value();

    CHECK_TRUE(run_ddl(db, "CREATE TABLE t (id INT PRIMARY KEY, name VARCHAR(10) NOT NULL);").ok());

    const auto missing_name = run_insert(db, "INSERT INTO t (id) VALUES (1);");
    CHECK_FALSE(missing_name.ok());
    CHECK_EQ(missing_name.status().code(), StatusCode::NullConstraintViolation);

    const auto missing_column = run_insert(db, "INSERT INTO t (id, nope) VALUES (1, 'x');");
    CHECK_FALSE(missing_column.ok());
    CHECK_EQ(missing_column.status().code(), StatusCode::ColumnNotFound);

    const auto bad_type = run_insert(db, "INSERT INTO t VALUES ('abc', 'x');");
    CHECK_FALSE(bad_type.ok());
    CHECK_EQ(bad_type.status().code(), StatusCode::TypeMismatch);
}

/// SELECT без FROM вычисляет константу.
MINIDB_TEST(database, select_constant_without_from) {
    minidb::test::TempFile file("minidb_db_constant.mdb");
    auto opened = Database::open(file.path(), true, kTestPoolBytes);
    CHECK_TRUE(opened.ok());
    Database& db = *opened.value();

    auto selected = run_select(db, "SELECT 1+2*3;");
    CHECK_TRUE(selected.ok());
    CHECK_EQ(selected.value().rows.size(), std::size_t{1});
    CHECK_EQ(selected.value().rows[0][0].as_bigint(), std::int64_t{7});
}

/// SELECT с WHERE фильтрует строки по условию.
MINIDB_TEST(database, where_filters_rows) {
    minidb::test::TempFile file("minidb_db_where.mdb");
    auto opened = Database::open(file.path(), true, kTestPoolBytes);
    CHECK_TRUE(opened.ok());
    Database& db = *opened.value();
    CHECK_TRUE(run_ddl(db, "CREATE TABLE t (id INT PRIMARY KEY);").ok());
    CHECK_TRUE(run_insert(db, "INSERT INTO t VALUES (1), (2), (3);").ok());

    const auto selected = run_select(db, "SELECT * FROM t WHERE id = 2;");
    CHECK_TRUE(selected.ok());
    CHECK_EQ(selected.value().rows.size(), std::size_t{1});
    CHECK_EQ(selected.value().rows[0][0].as_int(), std::int32_t{2});
}

/// COUNT по колонке не считает NULL.
MINIDB_TEST(database, count_column_skips_nulls) {
    minidb::test::TempFile file("minidb_db_count_null.mdb");
    auto opened = Database::open(file.path(), true, kTestPoolBytes);
    CHECK_TRUE(opened.ok());
    Database& db = *opened.value();
    CHECK_TRUE(run_ddl(db, "CREATE TABLE t (id INT PRIMARY KEY, age INT);").ok());
    CHECK_TRUE(run_insert(db, "INSERT INTO t VALUES (1, 10), (2, NULL), (3, 30);").ok());

    auto count_all = run_select(db, "SELECT COUNT(*) FROM t;");
    CHECK_TRUE(count_all.ok());
    CHECK_EQ(count_all.value().rows[0][0].as_bigint(), std::int64_t{3});

    auto count_age = run_select(db, "SELECT COUNT(age) FROM t;");
    CHECK_TRUE(count_age.ok());
    CHECK_EQ(count_age.value().rows[0][0].as_bigint(), std::int64_t{2});
}
