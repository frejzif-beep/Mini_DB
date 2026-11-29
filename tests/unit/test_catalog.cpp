// ============================================================================
//  Тесты: каталог таблиц
//
//  Проверяют создание и поиск таблиц без учёта регистра, запрет дубликатов,
//  удаление, сортировку имён, обрезку пробелов и отказ при некорректной схеме.
// ============================================================================

#include "framework.hpp"

#include "minidb/catalog/catalog.hpp"
#include "minidb/catalog/column.hpp"
#include "minidb/catalog/schema.hpp"
#include "minidb/common/status.hpp"

#include <string>
#include <string_view>
#include <vector>

using minidb::Catalog;
using minidb::Column;
using minidb::Schema;
using minidb::StatusCode;
using minidb::TypeId;

namespace {

/// Схема с одной колонкой INT PRIMARY KEY.
Schema simple_schema() {
    Column id;
    id.name = "id";
    id.type = TypeId::Int;
    id.primary_key = true;
    id.not_null = true;
    return Schema({std::move(id)});
}

}  // namespace

/// Создание и поиск таблицы.
MINIDB_TEST(catalog, create_and_find) {
    Catalog catalog;
    CHECK_TRUE(catalog.create_table("users", simple_schema()).ok());
    CHECK_TRUE(catalog.table_exists("users"));
    CHECK_EQ(catalog.table_count(), std::size_t{1});

    auto table = catalog.find_table("users");
    CHECK_TRUE(table.ok());
    CHECK_EQ(table.value()->name, std::string{"users"});
    CHECK_EQ(table.value()->schema.size(), std::size_t{1});
}

/// Имена таблиц сравниваются без учёта регистра.
MINIDB_TEST(catalog, duplicate_table_case_insensitive) {
    Catalog catalog;
    CHECK_TRUE(catalog.create_table("users", simple_schema()).ok());
    const auto status = catalog.create_table("USERS", simple_schema());
    CHECK_FALSE(status.ok());
    CHECK_EQ(status.code(), StatusCode::TableAlreadyExists);
    CHECK_EQ(catalog.table_count(), std::size_t{1});
}

/// Поиск без учёта регистра.
MINIDB_TEST(catalog, find_case_insensitive) {
    Catalog catalog;
    CHECK_TRUE(catalog.create_table("Users", simple_schema()).ok());
    auto table = catalog.find_table("users");
    CHECK_TRUE(table.ok());
    CHECK_EQ(table.value()->name, std::string{"Users"});
}

/// Удаление таблицы и повторное удаление.
MINIDB_TEST(catalog, drop_table) {
    Catalog catalog;
    CHECK_TRUE(catalog.create_table("users", simple_schema()).ok());
    CHECK_TRUE(catalog.drop_table("USERS").ok());
    CHECK_FALSE(catalog.table_exists("users"));
    CHECK_EQ(catalog.table_count(), std::size_t{0});

    const auto status = catalog.drop_table("users");
    CHECK_FALSE(status.ok());
    CHECK_EQ(status.code(), StatusCode::TableNotFound);
}

/// Поиск отсутствующей таблицы.
MINIDB_TEST(catalog, find_missing_table) {
    Catalog catalog;
    const auto table = catalog.find_table("missing");
    CHECK_FALSE(table.ok());
    CHECK_EQ(table.status().code(), StatusCode::TableNotFound);
}

/// Некорректная схема не попадает в каталог.
MINIDB_TEST(catalog, invalid_schema_not_added) {
    Catalog catalog;
    const auto status = catalog.create_table("bad", Schema{});
    CHECK_FALSE(status.ok());
    CHECK_EQ(status.code(), StatusCode::ConstraintViolation);
    CHECK_EQ(catalog.table_count(), std::size_t{0});
}

/// Имена таблиц сортируются без учёта регистра.
MINIDB_TEST(catalog, table_names_sorted) {
    Catalog catalog;
    CHECK_TRUE(catalog.create_table("zebra", simple_schema()).ok());
    CHECK_TRUE(catalog.create_table("Alpha", simple_schema()).ok());
    CHECK_TRUE(catalog.create_table("beta", simple_schema()).ok());

    const auto names = catalog.table_names();
    CHECK_EQ(names.size(), std::size_t{3});
    CHECK_EQ(names[0], std::string{"Alpha"});
    CHECK_EQ(names[1], std::string{"beta"});
    CHECK_EQ(names[2], std::string{"zebra"});
}

/// Имя таблицы обрезается по краям.
MINIDB_TEST(catalog, name_is_trimmed) {
    Catalog catalog;
    CHECK_TRUE(catalog.create_table("  users  ", simple_schema()).ok());
    auto table = catalog.find_table("users");
    CHECK_TRUE(table.ok());
    CHECK_EQ(table.value()->name, std::string{"users"});
}

/// Пустое имя таблицы запрещено.
MINIDB_TEST(catalog, empty_name_invalid) {
    Catalog catalog;
    const auto status = catalog.create_table("   ", simple_schema());
    CHECK_FALSE(status.ok());
    CHECK_EQ(status.code(), StatusCode::InvalidArgument);
    CHECK_EQ(catalog.table_count(), std::size_t{0});
}
