// ============================================================================
//  Тесты: парсер этапа 4
//
//  Проверяют UPDATE, DELETE, EXPLAIN, ORDER BY, LIMIT/OFFSET, IN/NOT IN,
//  BETWEEN/NOT BETWEEN и NOT LIKE, а также ошибки разбора новых конструкций.
// ============================================================================

#include "framework.hpp"

#include "minidb/common/status.hpp"
#include "minidb/sql/ast.hpp"
#include "minidb/sql/parser.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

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

/// Привести инструкцию к SELECT.
const SelectStmt& as_select(const Statement& statement) {
    return dynamic_cast<const SelectStmt&>(statement);
}

/// Привести инструкцию к UPDATE.
const UpdateStmt& as_update(const Statement& statement) {
    return dynamic_cast<const UpdateStmt&>(statement);
}

/// Привести инструкцию к DELETE.
const DeleteStmt& as_delete(const Statement& statement) {
    return dynamic_cast<const DeleteStmt&>(statement);
}

/// Привести инструкцию к EXPLAIN.
const ExplainStmt& as_explain(const Statement& statement) {
    return dynamic_cast<const ExplainStmt&>(statement);
}

/// Привести выражение к литералу.
const LiteralExpr& as_literal(const Expr& expression) {
    return dynamic_cast<const LiteralExpr&>(expression);
}

/// Привести выражение к бинарной операции.
const BinaryExpr& as_binary(const Expr& expression) {
    return dynamic_cast<const BinaryExpr&>(expression);
}

/// Привести выражение к IN.
const InExpr& as_in(const Expr& expression) {
    return dynamic_cast<const InExpr&>(expression);
}

/// Привести выражение к BETWEEN.
const BetweenExpr& as_between(const Expr& expression) {
    return dynamic_cast<const BetweenExpr&>(expression);
}

}  // namespace

/// UPDATE с несколькими присваиваниями и WHERE.
MINIDB_TEST(parser_stage4, update_assignments) {
    const auto statement = parse_ok("UPDATE users SET age = 18, name = 'Bob' WHERE id = 2;");
    CHECK(statement->kind() == StatementKind::Update);
    const auto& update = as_update(*statement);
    CHECK_EQ(update.table, std::string{"users"});
    CHECK_EQ(update.assignments.size(), std::size_t{2});
    CHECK_EQ(update.assignments[0].column, std::string{"age"});
    CHECK_EQ(as_literal(*update.assignments[0].value).value.as_int(), std::int32_t{18});
    CHECK_EQ(update.assignments[1].column, std::string{"name"});
    CHECK(update.where != nullptr);
}

/// UPDATE без WHERE.
MINIDB_TEST(parser_stage4, update_without_where) {
    const auto statement = parse_ok("UPDATE t SET a = a + 1;");
    const auto& update = as_update(*statement);
    CHECK_EQ(update.assignments.size(), std::size_t{1});
    CHECK(update.where == nullptr);
    CHECK(as_binary(*update.assignments[0].value).op == BinaryExpr::Op::Add);
}

/// DELETE с WHERE и без.
MINIDB_TEST(parser_stage4, delete_statements) {
    const auto with_where = parse_ok("DELETE FROM users WHERE age < 18;");
    CHECK(with_where->kind() == StatementKind::Delete);
    CHECK_EQ(as_delete(*with_where).table, std::string{"users"});
    CHECK(as_delete(*with_where).where != nullptr);

    const auto all = parse_ok("DELETE FROM users;");
    CHECK(as_delete(*all).where == nullptr);
}

/// EXPLAIN вложенной инструкции.
MINIDB_TEST(parser_stage4, explain) {
    const auto statement = parse_ok("EXPLAIN SELECT * FROM users WHERE age > 18;");
    CHECK(statement->kind() == StatementKind::Explain);
    const auto& explain = as_explain(*statement);
    CHECK(explain.statement != nullptr);
    CHECK(explain.statement->kind() == StatementKind::Select);

    const auto update = parse_ok("EXPLAIN UPDATE users SET age = 1;");
    CHECK(as_explain(*update).statement->kind() == StatementKind::Update);
}

/// ORDER BY с направлением по нескольким колонкам.
MINIDB_TEST(parser_stage4, order_by) {
    const auto statement = parse_ok("SELECT * FROM t ORDER BY a DESC, b ASC;");
    const auto& select = as_select(*statement);
    CHECK_EQ(select.order_by.size(), std::size_t{2});
    CHECK_TRUE(select.order_by[0].descending);
    CHECK_FALSE(select.order_by[1].descending);
}

/// LIMIT и OFFSET.
MINIDB_TEST(parser_stage4, limit_and_offset) {
    const auto statement = parse_ok("SELECT * FROM t LIMIT 10 OFFSET 5;");
    const auto& select = as_select(*statement);
    CHECK_TRUE(select.has_limit);
    CHECK_EQ(select.limit, std::int64_t{10});
    CHECK_TRUE(select.has_offset);
    CHECK_EQ(select.offset, std::int64_t{5});

    const auto only_limit = parse_ok("SELECT * FROM t LIMIT 3;");
    CHECK_TRUE(as_select(*only_limit).has_limit);
    CHECK_FALSE(as_select(*only_limit).has_offset);
}

/// IN и NOT IN.
MINIDB_TEST(parser_stage4, in_and_not_in) {
    const auto statement = parse_ok("SELECT * FROM t WHERE id IN (1, 2, 3);");
    const auto& in = as_in(*as_select(*statement).where);
    CHECK_FALSE(in.negated);
    CHECK_EQ(in.values.size(), std::size_t{3});
    CHECK_EQ(as_literal(*in.values[2]).value.as_int(), std::int32_t{3});

    const auto negated = parse_ok("SELECT * FROM t WHERE id NOT IN (1, 2);");
    CHECK_TRUE(as_in(*as_select(*negated).where).negated);
}

/// BETWEEN и NOT BETWEEN.
MINIDB_TEST(parser_stage4, between_and_not_between) {
    const auto statement = parse_ok("SELECT * FROM t WHERE age BETWEEN 18 AND 30;");
    const auto& between = as_between(*as_select(*statement).where);
    CHECK_FALSE(between.negated);
    CHECK_EQ(as_literal(*between.low).value.as_int(), std::int32_t{18});
    CHECK_EQ(as_literal(*between.high).value.as_int(), std::int32_t{30});

    const auto negated = parse_ok("SELECT * FROM t WHERE age NOT BETWEEN 18 AND 30;");
    CHECK_TRUE(as_between(*as_select(*negated).where).negated);
}

/// NOT LIKE даёт отдельную операцию.
MINIDB_TEST(parser_stage4, not_like) {
    const auto statement = parse_ok("SELECT * FROM t WHERE name NOT LIKE 'A%';");
    CHECK(as_binary(*as_select(*statement).where).op == BinaryExpr::Op::NotLike);
}

/// Ошибки разбора новых конструкций.
MINIDB_TEST(parser_stage4, syntax_errors) {
    CHECK_EQ(parse_error("UPDATE t a = 1;").code(), StatusCode::ParseError);
    CHECK_EQ(parse_error("DELETE t;").code(), StatusCode::ParseError);
    CHECK_EQ(parse_error("EXPLAIN;").code(), StatusCode::ParseError);
    CHECK_EQ(parse_error("SELECT * FROM t ORDER BY;").code(), StatusCode::ParseError);

    const auto negative_limit = parse_error("SELECT * FROM t LIMIT -1;");
    CHECK(negative_limit.message().find("LIMIT") != std::string_view::npos);
}
