// ============================================================================
//  Тесты: парсер этапа 6
//
//  Проверяют INNER/LEFT JOIN с ON, GROUP BY, HAVING, алиасы таблиц и ошибки
//  разбора новых конструкций.
// ============================================================================

#include "framework.hpp"

#include "minidb/common/status.hpp"
#include "minidb/sql/ast.hpp"
#include "minidb/sql/parser.hpp"

#include <cstddef>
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

/// Привести выражение к бинарной операции.
const BinaryExpr& as_binary(const Expr& expression) {
    return dynamic_cast<const BinaryExpr&>(expression);
}

}  // namespace

/// INNER JOIN с ON и алиасами.
MINIDB_TEST(parser_stage6, inner_join) {
    const auto statement =
        parse_ok("SELECT e.name FROM emp e JOIN dept d ON e.dept_id = d.id;");
    const auto& select = as_select(*statement);
    CHECK_EQ(select.from_table, std::string{"emp"});
    CHECK_EQ(select.from_alias, std::string{"e"});
    CHECK_EQ(select.joins.size(), std::size_t{1});
    CHECK_EQ(select.joins[0].table, std::string{"dept"});
    CHECK_EQ(select.joins[0].alias, std::string{"d"});
    CHECK_FALSE(select.joins[0].left);
    CHECK_TRUE(select.joins[0].on != nullptr);
    CHECK(as_binary(*select.joins[0].on).op == BinaryExpr::Op::Eq);
}

/// LEFT OUTER JOIN.
MINIDB_TEST(parser_stage6, left_join) {
    const auto statement =
        parse_ok("SELECT * FROM dept d LEFT OUTER JOIN emp e ON d.id = e.dept_id;");
    const auto& select = as_select(*statement);
    CHECK_EQ(select.joins.size(), std::size_t{1});
    CHECK_TRUE(select.joins[0].left);
    CHECK_EQ(select.joins[0].table, std::string{"emp"});
}

/// Несколько JOIN подряд.
MINIDB_TEST(parser_stage6, multiple_joins) {
    const auto statement = parse_ok(
        "SELECT * FROM a JOIN b ON a.id = b.a_id LEFT JOIN c ON b.id = c.b_id;");
    const auto& select = as_select(*statement);
    CHECK_EQ(select.joins.size(), std::size_t{2});
    CHECK_FALSE(select.joins[0].left);
    CHECK_TRUE(select.joins[1].left);
}

/// GROUP BY по нескольким выражениям и HAVING.
MINIDB_TEST(parser_stage6, group_by_and_having) {
    const auto statement = parse_ok(
        "SELECT d.name, COUNT(*) FROM emp e JOIN dept d ON e.dept_id = d.id "
        "GROUP BY d.name, e.dept_id HAVING COUNT(*) > 1;");
    const auto& select = as_select(*statement);
    CHECK_EQ(select.group_by.size(), std::size_t{2});
    CHECK_TRUE(select.having != nullptr);
    CHECK(as_binary(*select.having).op == BinaryExpr::Op::Gt);
}

/// HAVING без GROUP BY.
MINIDB_TEST(parser_stage6, having_without_group) {
    const auto statement = parse_ok("SELECT COUNT(*) FROM emp HAVING COUNT(*) > 0;");
    const auto& select = as_select(*statement);
    CHECK_TRUE(select.group_by.empty());
    CHECK_TRUE(select.having != nullptr);
}

/// Ошибки разбора JOIN и группировки.
MINIDB_TEST(parser_stage6, syntax_errors) {
    CHECK_EQ(parse_error("SELECT * FROM a JOIN b;").code(), StatusCode::ParseError);
    CHECK_EQ(parse_error("SELECT * FROM a JOIN ON a.id = b.id;").code(),
             StatusCode::ParseError);
    CHECK_EQ(parse_error("SELECT * FROM a GROUP a.id;").code(), StatusCode::ParseError);
    CHECK_EQ(parse_error("SELECT * FROM a GROUP BY;").code(), StatusCode::ParseError);
    CHECK_EQ(parse_error("SELECT * FROM a HAVING;").code(), StatusCode::ParseError);
}
