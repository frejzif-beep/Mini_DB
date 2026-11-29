// ============================================================================
//  Тесты: Column и Schema
//
//  Проверяют проверки DDL (пустая схема, дубликаты имён без учёта регистра,
//  типы, VARCHAR(n), единственность PRIMARY KEY, NOT NULL, DEFAULT),
//  поиск колонок и печать схемы в виде CREATE TABLE.
// ============================================================================

#include "framework.hpp"

#include "minidb/catalog/column.hpp"
#include "minidb/catalog/schema.hpp"
#include "minidb/common/status.hpp"

#include <string>
#include <string_view>
#include <vector>

using minidb::Column;
using minidb::Schema;
using minidb::StatusCode;
using minidb::TypeId;
using minidb::Value;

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

/// Пустая схема запрещена.
MINIDB_TEST(schema, empty_schema_invalid) {
    const Schema schema;
    const auto status = schema.validate();
    CHECK_FALSE(status.ok());
    CHECK_EQ(status.code(), StatusCode::ConstraintViolation);
}

/// Дубликаты имён колонок недопустимы без учёта регистра.
MINIDB_TEST(schema, duplicate_columns_case_insensitive) {
    const Schema schema({make_column("id", TypeId::Int), make_column("ID", TypeId::BigInt)});
    const auto status = schema.validate();
    CHECK_FALSE(status.ok());
    CHECK_EQ(status.code(), StatusCode::DuplicateColumn);
}

/// Недопустимый тип колонки.
MINIDB_TEST(schema, invalid_type) {
    const Schema schema({make_column("x", TypeId::Invalid)});
    const auto status = schema.validate();
    CHECK_FALSE(status.ok());
    CHECK_EQ(status.code(), StatusCode::TypeMismatch);
}

/// VARCHAR требует длину 1..65535.
MINIDB_TEST(schema, varchar_length_required) {
    const Schema zero({make_column("name", TypeId::Varchar, 0)});
    CHECK_EQ(zero.validate().code(), StatusCode::ConstraintViolation);

    const Schema too_long({make_column("name", TypeId::Varchar, 70000)});
    CHECK_EQ(too_long.validate().code(), StatusCode::ConstraintViolation);

    CHECK_TRUE(Schema({make_column("name", TypeId::Varchar, 50)}).validate().ok());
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

/// PRIMARY KEY подразумевает NOT NULL.
MINIDB_TEST(schema, primary_key_requires_not_null) {
    Column id = make_column("id", TypeId::Int);
    id.primary_key = true;
    const Schema schema({std::move(id)});
    const auto status = schema.validate();
    CHECK_FALSE(status.ok());
    CHECK_EQ(status.code(), StatusCode::ConstraintViolation);
}

/// NOT NULL не может иметь DEFAULT NULL.
MINIDB_TEST(schema, default_null_on_not_null) {
    Column age = make_column("age", TypeId::Int);
    age.not_null = true;
    age.has_default = true;
    age.default_value = Value::null();

    const Schema schema({std::move(age)});
    const auto status = schema.validate();
    CHECK_FALSE(status.ok());
    CHECK_EQ(status.code(), StatusCode::ConstraintViolation);
}

/// DEFAULT должен приводиться к типу колонки.
MINIDB_TEST(schema, default_type_mismatch) {
    Column age = make_column("age", TypeId::Int);
    age.has_default = true;
    age.default_value = Value::make_varchar("abc");

    const Schema schema({std::move(age)});
    const auto status = schema.validate();
    CHECK_FALSE(status.ok());
    CHECK_EQ(status.code(), StatusCode::TypeMismatch);
}

/// DEFAULT приводится к типу колонки (BIGINT -> INT допустим).
MINIDB_TEST(schema, default_is_castable) {
    Column age = make_column("age", TypeId::Int);
    age.has_default = true;
    age.default_value = Value::make_bigint(42);

    const Schema schema({std::move(age)});
    CHECK_TRUE(schema.validate().ok());
}

/// DEFAULT для VARCHAR не длиннее VARCHAR(n).
MINIDB_TEST(schema, default_varchar_too_long) {
    Column name = make_column("name", TypeId::Varchar, 3);
    name.has_default = true;
    name.default_value = Value::make_varchar("abcd");

    const Schema schema({std::move(name)});
    const auto status = schema.validate();
    CHECK_FALSE(status.ok());
    CHECK_EQ(status.code(), StatusCode::ConstraintViolation);
}

/// Печать схемы содержит таблицу, ограничения и DEFAULT.
MINIDB_TEST(schema, to_sql_contains_constraints) {
    Column id = make_column("id", TypeId::Int);
    id.primary_key = true;
    id.not_null = true;

    Column name = make_column("name", TypeId::Varchar, 50);
    name.not_null = true;

    Column age = make_column("age", TypeId::Int);
    age.has_default = true;
    age.default_value = Value::make_int(18);

    const Schema schema({std::move(id), std::move(name), std::move(age)});
    const std::string sql = schema.to_sql("users");

    CHECK(sql.find("CREATE TABLE users") != std::string::npos);
    CHECK(sql.find("PRIMARY KEY") != std::string::npos);
    CHECK(sql.find("VARCHAR(50)") != std::string::npos);
    CHECK(sql.find("NOT NULL") != std::string::npos);
    CHECK(sql.find("DEFAULT 18") != std::string::npos);
}

/// Пустая схема всё равно печатается без падения.
MINIDB_TEST(schema, to_sql_empty) {
    CHECK_EQ(Schema().to_sql("empty"), std::string{"CREATE TABLE empty ();\n"});
}
