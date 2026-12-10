// ============================================================================
//  Тесты: парсер SQL и AST
//
//  Проверяют CREATE TABLE (ограничения), INSERT (несколько строк), SELECT
//  (звёздочка, WHERE, функции), приоритеты операций, позиции ошибок и разбор
//  скрипта из нескольких инструкций.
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

/// Привести инструкцию к INSERT.
const InsertStmt& as_insert(const Statement& statement) {
    return dynamic_cast<const InsertStmt&>(statement);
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

/// Привести выражение к вызову функции.
const FunctionCallExpr& as_function(const Expr& expression) {
    return dynamic_cast<const FunctionCallExpr&>(expression);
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

/// SELECT * FROM users.
MINIDB_TEST(parser, select_star_from_table) {
    const auto statement = parse_ok("SELECT * FROM users;");
    const auto& select = as_select(*statement);
    CHECK_EQ(select.items.size(), std::size_t{1});
    CHECK_TRUE(select.items[0].star);
    CHECK_TRUE(select.has_from);
    CHECK_EQ(select.from_table, std::string{"users"});
}

/// AND связывает сильнее OR.
MINIDB_TEST(parser, select_where_and_or_precedence) {
    const auto statement = parse_ok("SELECT * FROM t WHERE a = 1 OR b = 2 AND c = 3;");
    const auto& root = as_binary(*as_select(*statement).where);
    CHECK(root.op == BinaryExpr::Op::Or);
    CHECK(as_binary(*root.left).op == BinaryExpr::Op::Eq);
    const auto& right = as_binary(*root.right);
    CHECK(right.op == BinaryExpr::Op::And);
}

/// COUNT(*) — вызов функции со звёздочкой.
MINIDB_TEST(parser, select_count_star) {
    const auto statement = parse_ok("SELECT COUNT(*) FROM t;");
    const auto& function = as_function(*as_select(*statement).items[0].expr);
    CHECK_EQ(function.name, std::string{"COUNT"});
    CHECK_TRUE(function.star);
    CHECK_TRUE(function.args.empty());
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

/// INSERT нескольких строк со списком колонок.
MINIDB_TEST(parser, insert_multi_row_with_columns) {
    const auto statement = parse_ok("INSERT INTO t (id, name) VALUES (1, 'a'), (2, 'b');");
    const auto& insert = as_insert(*statement);
    CHECK_EQ(insert.columns.size(), std::size_t{2});
    CHECK_EQ(insert.columns[0], std::string{"id"});
    CHECK_EQ(insert.columns[1], std::string{"name"});
    CHECK_EQ(insert.rows.size(), std::size_t{2});
    CHECK_EQ(as_literal(*insert.rows[1][0]).value.as_int(), std::int32_t{2});
}

/// Разбор скрипта из двух инструкций.
MINIDB_TEST(parser, script_two_statements) {
    auto result = Parser::parse_script("SELECT 1; SELECT 2;");
    CHECK_TRUE(result.ok());
    CHECK_EQ(result.value().size(), std::size_t{2});
}

/// Ошибка: пропущена точка с запятой.
MINIDB_TEST(parser, missing_semicolon) {
    const auto status = parse_error("SELECT 1");
    CHECK(status.message().find("';' в конце запроса") != std::string_view::npos);
}

/// Ошибка: неизвестная инструкция.
MINIDB_TEST(parser, unknown_statement) {
    const auto status = parse_error("GRANT ALL ON t;");
    CHECK(status.message().find("UPDATE или DELETE") != std::string_view::npos);
}

/// Ошибка содержит строку, позицию и подсветку `^`.
MINIDB_TEST(parser, error_has_position_and_caret) {
    const auto status = parse_error("SELECT * FROM;");
    CHECK(status.message().find("строка 1") != std::string_view::npos);
    CHECK(status.message().find("позиция 14") != std::string_view::npos);
    CHECK(status.message().find("^") != std::string_view::npos);
}
