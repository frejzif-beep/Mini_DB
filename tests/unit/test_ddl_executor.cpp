// ============================================================================
//  Тесты: исполнитель DDL
//
//  Проверяют CREATE TABLE с ограничениями и DEFAULT.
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
