// ============================================================================
//  Тесты: парсер этапа 4
//
//  Проверяют UPDATE, DELETE, ORDER BY и ошибки разбора новых конструкций.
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

/// Привести выражение к литералу.
const LiteralExpr& as_literal(const Expr& expression) {
    return dynamic_cast<const LiteralExpr&>(expression);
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

/// DELETE с WHERE и без.
MINIDB_TEST(parser_stage4, delete_statements) {
    const auto with_where = parse_ok("DELETE FROM users WHERE age < 18;");
    CHECK(with_where->kind() == StatementKind::Delete);
    CHECK_EQ(as_delete(*with_where).table, std::string{"users"});
    CHECK(as_delete(*with_where).where != nullptr);

    const auto all = parse_ok("DELETE FROM users;");
    CHECK(as_delete(*all).where == nullptr);
}

/// ORDER BY с направлением по нескольким колонкам.
MINIDB_TEST(parser_stage4, order_by) {
    const auto statement = parse_ok("SELECT * FROM t ORDER BY a DESC, b ASC;");
    const auto& select = as_select(*statement);
    CHECK_EQ(select.order_by.size(), std::size_t{2});
    CHECK_TRUE(select.order_by[0].descending);
    CHECK_FALSE(select.order_by[1].descending);
}

/// Ошибки разбора новых конструкций.
MINIDB_TEST(parser_stage4, syntax_errors) {
    CHECK_EQ(parse_error("UPDATE t a = 1;").code(), StatusCode::ParseError);
    CHECK_EQ(parse_error("DELETE t;").code(), StatusCode::ParseError);
    CHECK_EQ(parse_error("SELECT * FROM t ORDER BY;").code(), StatusCode::ParseError);

    const auto negative_limit = parse_error("SELECT * FROM t LIMIT -1;");
    CHECK(negative_limit.message().find("LIMIT") != std::string_view::npos);
}
