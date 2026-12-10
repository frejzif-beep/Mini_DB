// ============================================================================
//  Тесты: исполнитель DDL
//
//  Проверяют CREATE TABLE с ограничениями и DEFAULT, DROP TABLE и понятные
//  ошибки каталога.
// ============================================================================

#include "framework.hpp"

#include "minidb/catalog/catalog.hpp"
#include "minidb/catalog/column.hpp"
#include "minidb/catalog/schema.hpp"
#include "minidb/common/status.hpp"
#include "minidb/exec/ddl_executor.hpp"
#include "minidb/sql/parser.hpp"

#include <string>
#include <string_view>

using minidb::Catalog;
using minidb::Status;
using minidb::StatusCode;
using minidb::exec::DdlResult;
using minidb::exec::execute_ddl;
using minidb::sql::Parser;

namespace {

/// Разобрать SQL и выполнить DDL; при ошибке провалить тест.
DdlResult run_ok(Catalog& catalog, std::string_view sql) {
    auto parsed = Parser::parse(sql);
    if (!parsed.ok()) {
        ::minidb::test::fail("не удалось разобрать: " + parsed.status().to_string(), __FILE__,
                             __LINE__);
    }
    auto result = execute_ddl(catalog, *parsed.value());
    if (!result.ok()) {
        ::minidb::test::fail("DDL завершился ошибкой: " + result.status().to_string(), __FILE__,
                             __LINE__);
    }
    return std::move(result).value();
}

/// Выполнить DDL, который обязан завершиться ошибкой.
Status run_error(Catalog& catalog, std::string_view sql) {
    auto parsed = Parser::parse(sql);
    if (!parsed.ok()) {
        ::minidb::test::fail("не удалось разобрать: " + parsed.status().to_string(), __FILE__,
                             __LINE__);
    }
    auto result = execute_ddl(catalog, *parsed.value());
    CHECK_FALSE(result.ok());
    return result.status();
}

}  // namespace

/// CREATE TABLE добавляет таблицу со всеми ограничениями.
MINIDB_TEST(ddl, create_table_adds_to_catalog) {
    Catalog catalog;
    const auto result = run_ok(
        catalog,
        "CREATE TABLE users (id INT PRIMARY KEY, name VARCHAR(50) NOT NULL, age INT DEFAULT 18);");

    CHECK(result.summary.find("CREATE TABLE users") != std::string::npos);
    CHECK_EQ(catalog.table_count(), std::size_t{1});

    auto table = catalog.find_table("users");
    CHECK_TRUE(table.ok());
    const auto& schema = table.value()->schema;
    CHECK_EQ(schema.size(), std::size_t{3});

    const auto* id = schema.find("id");
    CHECK(id != nullptr);
    CHECK_TRUE(id->primary_key);
    CHECK_TRUE(id->not_null);

    const auto* name = schema.find("name");
    CHECK(name != nullptr);
    CHECK_TRUE(name->not_null);
    CHECK_EQ(name->type, minidb::TypeId::Varchar);
    CHECK_EQ(name->varchar_length, std::size_t{50});

    const auto* age = schema.find("age");
    CHECK(age != nullptr);
    CHECK_TRUE(age->has_default);
    CHECK_EQ(age->default_value.as_int(), std::int32_t{18});
}

/// DEFAULT со строкой сохраняется как VARCHAR.
MINIDB_TEST(ddl, default_string) {
    Catalog catalog;
    run_ok(catalog, "CREATE TABLE t (name VARCHAR(10) DEFAULT 'x');");
    auto table = catalog.find_table("t");
    CHECK_TRUE(table.ok());
    const auto* column = table.value()->schema.find("name");
    CHECK(column != nullptr);
    CHECK_EQ(column->default_value.as_varchar(), std::string{"x"});
}

/// PRIMARY KEY автоматически делает колонку NOT NULL.
MINIDB_TEST(ddl, primary_key_implies_not_null) {
    Catalog catalog;
    run_ok(catalog, "CREATE TABLE t (id INT PRIMARY KEY);");
    auto table = catalog.find_table("t");
    CHECK_TRUE(table.ok());
    CHECK_TRUE(table.value()->schema.find("id")->not_null);
}

/// DROP TABLE удаляет таблицу; повторный DROP — ошибка.
MINIDB_TEST(ddl, drop_table) {
    Catalog catalog;
    run_ok(catalog, "CREATE TABLE users (id INT PRIMARY KEY);");
    const auto result = run_ok(catalog, "DROP TABLE users;");
    CHECK(result.summary.find("DROP TABLE users") != std::string::npos);
    CHECK_EQ(catalog.table_count(), std::size_t{0});

    const auto status = run_error(catalog, "DROP TABLE users;");
    CHECK_EQ(status.code(), StatusCode::TableNotFound);
}

/// Дубликаты колонок обнаруживаются при создании.
MINIDB_TEST(ddl, duplicate_column_error) {
    Catalog catalog;
    const auto status = run_error(catalog, "CREATE TABLE t (id INT, ID BIGINT);");
    CHECK_EQ(status.code(), StatusCode::DuplicateColumn);
    CHECK_EQ(catalog.table_count(), std::size_t{0});
}

/// Не-DDL инструкция не выполняется исполнителем DDL.
MINIDB_TEST(ddl, insert_is_not_ddl) {
    Catalog catalog;
    auto parsed = Parser::parse("INSERT INTO t VALUES (1);");
    CHECK_TRUE(parsed.ok());
    const auto result = execute_ddl(catalog, *parsed.value());
    CHECK_FALSE(result.ok());
    CHECK_EQ(result.status().code(), StatusCode::NotImplemented);
}
