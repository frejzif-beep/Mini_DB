// ============================================================================
//  Тесты: парсер SQL и AST
//
//  Проверяют приоритеты операций, ограничения CREATE TABLE и позиции ошибок.
// ============================================================================

#include "framework.hpp"

#include "minidb/common/status.hpp"
#include "minidb/sql/ast.hpp"
#include "minidb/sql/parser.hpp"

#include <cstdint>
#include <string>
#include <string_view>

using minidb::Status;
using minidb::StatusCode;
using namespace minidb::sql;

namespace {

/// Разобрать запрос, провалив тест при ошибке.
StatementPtr parse_ok(std::string_view sql) {
    auto result = Parser::parse(sql);
    if (!result.ok()) {
        ::minidb::test::fail("не удалось разобрать: " + result.status().to_string(), __FILE__,
                             __LINE__);
    }
    return std::move(result).value();
}

/// Разобрать заведомо плохой запрос и вернуть статус ошибки.
Status parse_error(std::string_view sql) {
    auto result = Parser::parse(sql);
    CHECK_FALSE(result.ok());
    return result.status();
}

/// Привести инструкцию к CREATE TABLE.
const CreateTableStmt& as_create(const Statement& statement) {
    return dynamic_cast<const CreateTableStmt&>(statement);
}

/// Привести инструкцию к SELECT.
const SelectStmt& as_select(const Statement& statement) {
    return dynamic_cast<const SelectStmt&>(statement);
}

/// Привести выражение к бинарной операции.
const BinaryExpr& as_binary(const Expr& expression) {
    return dynamic_cast<const BinaryExpr&>(expression);
}

/// Привести выражение к литералу.
const LiteralExpr& as_literal(const Expr& expression) {
    return dynamic_cast<const LiteralExpr&>(expression);
}

}  // namespace

/// SELECT 1+2*3: умножение выполняется раньше сложения.
MINIDB_TEST(parser, select_arithmetic_precedence) {
    const auto statement = parse_ok("SELECT 1+2*3;");
    const auto& select = as_select(*statement);
    CHECK_EQ(select.items.size(), std::size_t{1});
    CHECK(select.items[0].expr != nullptr);

    const auto& add = as_binary(*select.items[0].expr);
    CHECK(add.op == BinaryExpr::Op::Add);
    CHECK_EQ(as_literal(*add.left).value.as_int(), std::int32_t{1});

    const auto& multiply = as_binary(*add.right);
    CHECK(multiply.op == BinaryExpr::Op::Mul);
    CHECK_EQ(as_literal(*multiply.left).value.as_int(), std::int32_t{2});
    CHECK_EQ(as_literal(*multiply.right).value.as_int(), std::int32_t{3});
}

/// Ограничения колонок: PRIMARY KEY, NOT NULL, UNIQUE.
MINIDB_TEST(parser, create_table_constraints) {
    const auto statement = parse_ok(
        "CREATE TABLE users (id INT PRIMARY KEY, name VARCHAR(50) NOT NULL UNIQUE);");
    const auto& create = as_create(*statement);
    CHECK_TRUE(create.columns[0].primary_key);
    CHECK_TRUE(create.columns[0].not_null);
    CHECK_TRUE(create.columns[1].not_null);
    CHECK_TRUE(create.columns[1].unique);
    CHECK_FALSE(create.columns[1].primary_key);
}

/// Ошибка содержит строку, позицию и подсветку `^`.
MINIDB_TEST(parser, error_has_position_and_caret) {
    const auto status = parse_error("SELECT * FROM;");
    CHECK(status.message().find("строка 1") != std::string_view::npos);
    CHECK(status.message().find("позиция 14") != std::string_view::npos);
    CHECK(status.message().find("^") != std::string_view::npos);
}
