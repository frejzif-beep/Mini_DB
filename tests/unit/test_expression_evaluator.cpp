// ============================================================================
//  Тесты: вычисление выражений над строкой
//
//  Проверяют арифметику и ссылки на колонки, трёхзначную логику NULL,
//  сравнения, IS NULL, LIKE/NOT LIKE, IN/NOT IN, BETWEEN/NOT BETWEEN,
//  простые функции (LOWER, UPPER, LENGTH, ABS) и коды ошибок.
// ============================================================================

#include "framework.hpp"

#include "minidb/catalog/schema.hpp"
#include "minidb/common/status.hpp"
#include "minidb/common/type_id.hpp"
#include "minidb/common/value.hpp"
#include "minidb/exec/expression_evaluator.hpp"
#include "minidb/sql/ast.hpp"
#include "minidb/sql/parser.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using minidb::Column;
using minidb::Schema;
using minidb::StatusCode;
using minidb::TypeId;
using minidb::Value;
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

/// Вычислить выражение в контексте строки.
Value eval(std::string_view expression, const Row& row, const RowContext& context) {
    auto statement = parse_select("SELECT " + std::string(expression) + ";");
    auto result = evaluate_expression(first_expr(*statement), row, context);
    if (!result.ok()) {
        ::minidb::test::fail("ошибка вычисления: " + result.status().to_string(), __FILE__,
                             __LINE__);
    }
    return std::move(result).value();
}

/// Вычислить предикат (true / false / NULL).
std::optional<bool> truth(std::string_view expression, const Row& row, const RowContext& context) {
    auto statement = parse_select("SELECT " + std::string(expression) + ";");
    auto result = evaluate_truth(first_expr(*statement), row, context);
    if (!result.ok()) {
        ::minidb::test::fail("ошибка предиката: " + result.status().to_string(), __FILE__,
                             __LINE__);
    }
    return result.value();
}

/// Вычислить выражение, ожидая ошибку.
minidb::Status eval_error(std::string_view expression, const Row& row, const RowContext& context) {
    auto statement = parse_select("SELECT " + std::string(expression) + ";");
    auto result = evaluate_expression(first_expr(*statement), row, context);
    CHECK_FALSE(result.ok());
    return result.status();
}

/// Строка и контекст для большинства тестов.
struct Fixture {
    Schema schema = make_schema();
    Row row{Value::make_int(1), Value::make_varchar("Alice"), Value::make_int(30)};
    RowContext context{&schema, "users", ""};
};

}  // namespace

/// Арифметика и ссылки на колонки.
MINIDB_TEST(expression_evaluator, arithmetic_and_columns) {
    Fixture fixture;
    CHECK_EQ(eval("1 + 2 * 3", fixture.row, fixture.context).as_bigint(), std::int64_t{7});
    CHECK_EQ(eval("(1 + 2) * 3", fixture.row, fixture.context).as_bigint(), std::int64_t{9});
    CHECK_EQ(eval("id + age", fixture.row, fixture.context).as_bigint(), std::int64_t{31});
    CHECK_EQ(eval("age / 4", fixture.row, fixture.context).as_bigint(), std::int64_t{7});
    CHECK_EQ(eval("age % 4", fixture.row, fixture.context).as_bigint(), std::int64_t{2});
    CHECK_EQ(eval("-age", fixture.row, fixture.context).as_int(), std::int32_t{-30});
}

/// NULL распространяется по SQL-правилам.
MINIDB_TEST(expression_evaluator, null_propagation) {
    Fixture fixture;
    CHECK_TRUE(eval("age + NULL", fixture.row, fixture.context).is_null());
    CHECK_TRUE(eval("NULL * 2", fixture.row, fixture.context).is_null());
    CHECK_TRUE(eval("NULL = 1", fixture.row, fixture.context).is_null());
    CHECK_TRUE(eval("name LIKE NULL", fixture.row, fixture.context).is_null());
    CHECK_TRUE(eval("-NULL", fixture.row, fixture.context).is_null());
}

/// Сравнения возвращают BOOL.
MINIDB_TEST(expression_evaluator, comparisons) {
    Fixture fixture;
    CHECK_TRUE(eval("age > 18", fixture.row, fixture.context).as_bool());
    CHECK_TRUE(eval("age >= 30", fixture.row, fixture.context).as_bool());
    CHECK_FALSE(eval("age < 30", fixture.row, fixture.context).as_bool());
    CHECK_TRUE(eval("name = 'Alice'", fixture.row, fixture.context).as_bool());
    CHECK_FALSE(eval("id <> 1", fixture.row, fixture.context).as_bool());
}

/// Трёхзначная логика AND/OR.
MINIDB_TEST(expression_evaluator, three_valued_logic) {
    Fixture fixture;
    const auto unknown_and = truth("(age > 10) AND NULL", fixture.row, fixture.context);
    CHECK_FALSE(unknown_and.has_value());

    const auto false_and = truth("(age < 10) AND NULL", fixture.row, fixture.context);
    CHECK_TRUE(false_and.has_value());
    CHECK_FALSE(*false_and);

    const auto true_or = truth("(age > 10) OR NULL", fixture.row, fixture.context);
    CHECK_TRUE(true_or.has_value());
    CHECK_TRUE(*true_or);

    const auto null_or = truth("NULL OR NULL", fixture.row, fixture.context);
    CHECK_FALSE(null_or.has_value());
}

/// LIKE и NOT LIKE с `%` и `_`.
MINIDB_TEST(expression_evaluator, like_and_not_like) {
    Fixture fixture;
    CHECK_TRUE(eval("name LIKE 'A%'", fixture.row, fixture.context).as_bool());
    CHECK_TRUE(eval("name LIKE '_lice'", fixture.row, fixture.context).as_bool());
    CHECK_TRUE(eval("name LIKE '%ic%'", fixture.row, fixture.context).as_bool());
    CHECK_FALSE(eval("name LIKE 'B%'", fixture.row, fixture.context).as_bool());
    CHECK_TRUE(eval("name NOT LIKE 'B%'", fixture.row, fixture.context).as_bool());
}

/// like_match напрямую, включая UTF-8.
MINIDB_TEST(expression_evaluator, like_match_utf8) {
    CHECK_TRUE(like_match("hello", "h_llo"));
    CHECK_TRUE(like_match("hello", "h%"));
    CHECK_FALSE(like_match("hello", "H%"));
    CHECK_TRUE(like_match("Привет", "П%"));
    CHECK_TRUE(like_match("Привет", "П____т"));
    CHECK_FALSE(like_match("", "_"));
}

/// IN и NOT IN.
MINIDB_TEST(expression_evaluator, in_and_not_in) {
    Fixture fixture;
    CHECK_TRUE(eval("age IN (10, 20, 30)", fixture.row, fixture.context).as_bool());
    CHECK_FALSE(eval("age IN (10, 20)", fixture.row, fixture.context).as_bool());
    CHECK_TRUE(eval("age NOT IN (10, 20)", fixture.row, fixture.context).as_bool());
    CHECK_TRUE(eval("age IN (10, NULL)", fixture.row, fixture.context).is_null());
}

/// BETWEEN и NOT BETWEEN.
MINIDB_TEST(expression_evaluator, between_and_not_between) {
    Fixture fixture;
    CHECK_TRUE(eval("age BETWEEN 18 AND 40", fixture.row, fixture.context).as_bool());
    CHECK_TRUE(eval("age BETWEEN 30 AND 30", fixture.row, fixture.context).as_bool());
    CHECK_FALSE(eval("age BETWEEN 40 AND 50", fixture.row, fixture.context).as_bool());
    CHECK_TRUE(eval("age NOT BETWEEN 40 AND 50", fixture.row, fixture.context).as_bool());
    CHECK_TRUE(eval("age BETWEEN 40 AND NULL", fixture.row, fixture.context).is_null());
}

/// IS NULL и IS NOT NULL.
MINIDB_TEST(expression_evaluator, is_null) {
    Fixture fixture;
    CHECK_TRUE(eval("NULL IS NULL", fixture.row, fixture.context).as_bool());
    CHECK_FALSE(eval("age IS NULL", fixture.row, fixture.context).as_bool());
    CHECK_TRUE(eval("age IS NOT NULL", fixture.row, fixture.context).as_bool());
}

/// Скалярные функции LOWER, UPPER, LENGTH, ABS.
MINIDB_TEST(expression_evaluator, scalar_functions) {
    Fixture fixture;
    CHECK_EQ(eval("LOWER('ABC')", fixture.row, fixture.context).as_varchar(), std::string{"abc"});
    CHECK_EQ(eval("UPPER(name)", fixture.row, fixture.context).as_varchar(), std::string{"ALICE"});
    CHECK_EQ(eval("LENGTH(name)", fixture.row, fixture.context).as_int(), std::int32_t{5});
    CHECK_EQ(eval("ABS(-7)", fixture.row, fixture.context).as_int(), std::int32_t{7});
    CHECK_TRUE(eval("LOWER(NULL)", fixture.row, fixture.context).is_null());
}

/// Ошибки: неизвестная колонка, деление на ноль, несовместимые типы.
MINIDB_TEST(expression_evaluator, errors) {
    Fixture fixture;
    CHECK_EQ(eval_error("nope", fixture.row, fixture.context).code(),
             StatusCode::ColumnNotFound);
    CHECK_EQ(eval_error("age / 0", fixture.row, fixture.context).code(),
             StatusCode::ConstraintViolation);
    CHECK_EQ(eval_error("name + 1", fixture.row, fixture.context).code(),
             StatusCode::TypeMismatch);
}

/// Текстовое представление выражения.
MINIDB_TEST(expression_evaluator, format_expression) {
    auto statement = parse_select("SELECT id + 1;");
    CHECK_EQ(format_expression(first_expr(*statement)), std::string{"(id + 1)"});

    auto between = parse_select("SELECT age BETWEEN 1 AND 5;");
    CHECK_EQ(format_expression(first_expr(*between)), std::string{"age BETWEEN 1 AND 5"});
}
