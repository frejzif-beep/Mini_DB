// ============================================================================
//  Тесты: парсер этапа 6
//
//  Проверяют INNER JOIN с ON, алиасы таблиц, GROUP BY и HAVING.
// ============================================================================

#include "framework.hpp"

#include "minidb/sql/ast.hpp"
#include "minidb/sql/parser.hpp"

#include <cstddef>
#include <string>
#include <string_view>
#include <utility>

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
