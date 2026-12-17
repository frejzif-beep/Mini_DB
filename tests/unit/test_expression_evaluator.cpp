// ============================================================================
//  Тесты: вычисление выражений над строкой
//
//  Проверяют арифметику и ссылки на колонки, а также трёхзначную логику NULL.
// ============================================================================

#include "framework.hpp"

#include "minidb/catalog/schema.hpp"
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

/// Строка и контекст для тестов.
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
