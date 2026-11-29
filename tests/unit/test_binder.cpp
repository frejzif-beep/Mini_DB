// ============================================================================
//  Тесты: семантический анализ выражений (Binder)
//
//  Проверяют вывод типов для колонок, арифметики, сравнений и функций,
//  проверку квалификаторов таблиц, алиасов и понятные коды ошибок
//  (неизвестная колонка, несовместимый тип, неизвестная функция).
// ============================================================================

#include "framework.hpp"

#include "minidb/catalog/schema.hpp"
#include "minidb/common/result.hpp"
#include "minidb/common/status.hpp"
#include "minidb/common/type_id.hpp"
#include "minidb/exec/binder.hpp"
#include "minidb/exec/expression_evaluator.hpp"
#include "minidb/sql/ast.hpp"
#include "minidb/sql/parser.hpp"

#include <string>
#include <string_view>
#include <utility>
#include <vector>

using minidb::Column;
using minidb::Result;
using minidb::Schema;
using minidb::StatusCode;
using minidb::TypeId;
using namespace minidb::exec;
using namespace minidb::sql;

namespace {

/// Схема `users(id INT, name VARCHAR(20), age INT)`.
Schema make_schema() {
    std::vector<Column> columns(3);
    columns[0].name = "id";
    columns[0].type = TypeId::Int;
    columns[1].name = "name";
    columns[1].type = TypeId::Varchar;
    columns[1].varchar_length = 20;
    columns[2].name = "age";
    columns[2].type = TypeId::Int;
    return Schema(std::move(columns));
}

/// Разобрать `SELECT <sql>;` и вернуть инструкцию.
StatementPtr parse_select(std::string_view sql) {
    auto result = Parser::parse(sql);
    if (!result.ok()) {
        ::minidb::test::fail("не удалось разобрать: " + result.status().to_string(), __FILE__,
                             __LINE__);
    }
    return std::move(result).value();
}

/// Первое выражение списка SELECT.
const Expr& first_expr(const Statement& statement) {
    return *static_cast<const SelectStmt&>(statement).items[0].expr;
}

/// Вывести тип выражения или провалить тест.
TypeId infer_ok(std::string_view expression, const RowContext& context) {
    auto statement = parse_select("SELECT " + std::string(expression) + ";");
    auto result = Binder::infer_type(first_expr(*statement), context);
    if (!result.ok()) {
        ::minidb::test::fail("не удалось вывести тип: " + result.status().to_string(), __FILE__,
                             __LINE__);
    }
    return result.value();
}

/// Вывести тип выражения, ожидая ошибку.
StatusCode infer_error(std::string_view expression, const RowContext& context) {
    auto statement = parse_select("SELECT " + std::string(expression) + ";");
    auto result = Binder::infer_type(first_expr(*statement), context);
    CHECK_FALSE(result.ok());
    return result.status().code();
}

}  // namespace

/// Типы колонок, арифметики и сравнений.
MINIDB_TEST(binder, infer_types) {
    const Schema schema = make_schema();
    const RowContext context{&schema, "users", ""};

    CHECK_EQ(infer_ok("id", context), TypeId::Int);
    CHECK_EQ(infer_ok("name", context), TypeId::Varchar);
    CHECK_EQ(infer_ok("age + 1", context), TypeId::BigInt);
    CHECK_EQ(infer_ok("age + 1.5", context), TypeId::Double);
    CHECK_EQ(infer_ok("age > 1", context), TypeId::Bool);
    CHECK_EQ(infer_ok("id IS NULL", context), TypeId::Bool);
    CHECK_EQ(infer_ok("id IN (1, 2)", context), TypeId::Bool);
    CHECK_EQ(infer_ok("id BETWEEN 1 AND 5", context), TypeId::Bool);
    CHECK_EQ(infer_ok("name LIKE 'A%'", context), TypeId::Bool);
}

/// Типы скалярных функций.
MINIDB_TEST(binder, function_types) {
    const Schema schema = make_schema();
    const RowContext context{&schema, "users", ""};

    CHECK_EQ(infer_ok("LOWER(name)", context), TypeId::Varchar);
    CHECK_EQ(infer_ok("UPPER(name)", context), TypeId::Varchar);
    CHECK_EQ(infer_ok("LENGTH(name)", context), TypeId::Int);
    CHECK_EQ(infer_ok("ABS(-age)", context), TypeId::Int);
    CHECK_EQ(infer_ok("COUNT(*)", context), TypeId::BigInt);
}

/// Квалификаторы таблицы и алиаса.
MINIDB_TEST(binder, table_qualifiers) {
    const Schema schema = make_schema();
    const RowContext context{&schema, "users", "u"};

    CHECK_EQ(infer_ok("users.id", context), TypeId::Int);
    CHECK_EQ(infer_ok("u.age", context), TypeId::Int);
    CHECK_EQ(infer_error("x.id", context), StatusCode::ColumnNotFound);
}

/// Ошибки: неизвестная колонка, тип, функция, аргументы.
MINIDB_TEST(binder, error_codes) {
    const Schema schema = make_schema();
    const RowContext context{&schema, "users", ""};

    CHECK_EQ(infer_error("nope", context), StatusCode::ColumnNotFound);
    CHECK_EQ(infer_error("name + 1", context), StatusCode::TypeMismatch);
    CHECK_EQ(infer_error("NOPE(1)", context), StatusCode::NotImplemented);
    CHECK_EQ(infer_error("LOWER(name, name)", context), StatusCode::InvalidArgument);
    CHECK_EQ(infer_error("ABS(name)", context), StatusCode::TypeMismatch);
}

/// bind_where: nullptr допустим, корректное и некорректное условие.
MINIDB_TEST(binder, bind_where) {
    const Schema schema = make_schema();
    const RowContext context{&schema, "users", ""};

    CHECK_TRUE(Binder::bind_where(nullptr, context).ok());

    auto good = parse_select("SELECT * FROM users WHERE age >= 18;");
    const auto& good_select = static_cast<const SelectStmt&>(*good);
    CHECK_TRUE(Binder::bind_where(good_select.where.get(), context).ok());

    auto bad = parse_select("SELECT * FROM users WHERE nope = 1;");
    const auto& bad_select = static_cast<const SelectStmt&>(*bad);
    const auto status = Binder::bind_where(bad_select.where.get(), context);
    CHECK_FALSE(status.ok());
    CHECK_EQ(status.code(), StatusCode::ColumnNotFound);
}
