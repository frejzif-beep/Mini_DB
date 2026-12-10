// ============================================================================
//  Тесты: Column и Schema
//
//  Проверяют проверки DDL (дубликаты имён без учёта регистра,
//  единственность PRIMARY KEY), поиск колонок и печать схемы.
// ============================================================================

#include "framework.hpp"

#include "minidb/catalog/column.hpp"
#include "minidb/catalog/schema.hpp"
#include "minidb/common/status.hpp"

#include <string>
#include <string_view>
#include <utility>
#include <vector>

using minidb::Column;
using minidb::Schema;
using minidb::StatusCode;
using minidb::TypeId;

namespace {

/// Создать простую колонку.
Column make_column(std::string name, TypeId type, std::size_t varchar_length = 0) {
    Column column;
    column.name = std::move(name);
    column.type = type;
    column.varchar_length = varchar_length;
    return column;
}

}  // namespace

/// Корректная схема: поиск без учёта регистра и PRIMARY KEY.
MINIDB_TEST(schema, valid_schema_and_lookup) {
    Column id = make_column("id", TypeId::Int);
    id.primary_key = true;
    id.not_null = true;

    Column name = make_column("name", TypeId::Varchar, 50);
    name.not_null = true;

    const Schema schema({std::move(id), std::move(name)});
    CHECK_TRUE(schema.validate().ok());
    CHECK_EQ(schema.size(), std::size_t{2});
    CHECK_EQ(schema.find("ID")->name, std::string{"id"});
    CHECK_EQ(schema.find("NAME")->name, std::string{"name"});
    CHECK_FALSE(schema.find("missing") != nullptr);
    CHECK_EQ(schema.index_of("Name").value(), std::size_t{1});
    CHECK_EQ(schema.primary_key()->name, std::string{"id"});
}

/// Дубликаты имён колонок недопустимы без учёта регистра.
MINIDB_TEST(schema, duplicate_columns_case_insensitive) {
    const Schema schema({make_column("id", TypeId::Int), make_column("ID", TypeId::BigInt)});
    const auto status = schema.validate();
    CHECK_FALSE(status.ok());
    CHECK_EQ(status.code(), StatusCode::DuplicateColumn);
}

/// PRIMARY KEY может быть только у одной колонки.
MINIDB_TEST(schema, only_one_primary_key) {
    Column first = make_column("a", TypeId::Int);
    first.primary_key = true;
    first.not_null = true;
    Column second = make_column("b", TypeId::Int);
    second.primary_key = true;
    second.not_null = true;

    const Schema schema({std::move(first), std::move(second)});
    const auto status = schema.validate();
    CHECK_FALSE(status.ok());
    CHECK_EQ(status.code(), StatusCode::ConstraintViolation);
}
