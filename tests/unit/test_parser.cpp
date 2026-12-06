// ============================================================================
//  Тесты: парсер SQL и AST
//
//  Проверяют CREATE TABLE (типы, ограничения, DEFAULT, PRIMARY KEY),
//  INSERT (одна и несколько строк, список колонок), SELECT (звёздочка,
//  псевдонимы, FROM, WHERE, функции), приоритеты операций, позиции ошибок
//  и разбор скрипта из нескольких инструкций.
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

/// Привести выражение к унарной операции.
const UnaryExpr& as_unary(const Expr& expression) {
    return dynamic_cast<const UnaryExpr&>(expression);
}

/// Привести выражение к ссылке на колонку.
const ColumnRefExpr& as_column(const Expr& expression) {
    return dynamic_cast<const ColumnRefExpr&>(expression);
}

/// Привести выражение к вызову функции.
const FunctionCallExpr& as_function(const Expr& expression) {
    return dynamic_cast<const FunctionCallExpr&>(expression);
}

/// Привести выражение к проверке IS NULL.
const IsNullExpr& as_is_null(const Expr& expression) {
    return dynamic_cast<const IsNullExpr&>(expression);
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

/// Список колонок и псевдоним через AS.
MINIDB_TEST(parser, select_columns_and_alias) {
    const auto statement = parse_ok("SELECT id, name AS n FROM users;");
    const auto& select = as_select(*statement);
    CHECK_EQ(select.items.size(), std::size_t{2});
    CHECK_EQ(as_column(*select.items[0].expr).name, std::string{"id"});
    CHECK_EQ(as_column(*select.items[1].expr).name, std::string{"name"});
    CHECK_EQ(select.items[1].alias, std::string{"n"});
}

/// Псевдоним таблицы без AS.
MINIDB_TEST(parser, select_table_alias) {
    const auto statement = parse_ok("SELECT u.id FROM users u;");
    const auto& select = as_select(*statement);
    CHECK_EQ(select.from_table, std::string{"users"});
    CHECK_EQ(select.from_alias, std::string{"u"});
    const auto& column = as_column(*select.items[0].expr);
    CHECK_EQ(column.table, std::string{"u"});
    CHECK_EQ(column.name, std::string{"id"});
}

/// SELECT DISTINCT.
MINIDB_TEST(parser, select_distinct) {
    const auto statement = parse_ok("SELECT DISTINCT age FROM users;");
    CHECK_TRUE(as_select(*statement).distinct);
}

/// Сравнение в WHERE.
MINIDB_TEST(parser, select_where_comparison) {
    const auto statement = parse_ok("SELECT * FROM users WHERE age >= 18;");
    const auto& where = as_binary(*as_select(*statement).where);
    CHECK(where.op == BinaryExpr::Op::GtEq);
    CHECK_EQ(as_column(*where.left).name, std::string{"age"});
    CHECK_EQ(as_literal(*where.right).value.as_int(), std::int32_t{18});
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

/// NOT в WHERE.
MINIDB_TEST(parser, select_where_not) {
    const auto statement = parse_ok("SELECT * FROM t WHERE NOT active;");
    const auto& unary = as_unary(*as_select(*statement).where);
    CHECK(unary.op == UnaryExpr::Op::Not);
    CHECK_EQ(as_column(*unary.operand).name, std::string{"active"});
}

/// IS NOT NULL.
MINIDB_TEST(parser, select_where_is_not_null) {
    const auto statement = parse_ok("SELECT * FROM t WHERE name IS NOT NULL;");
    const auto& check = as_is_null(*as_select(*statement).where);
    CHECK_TRUE(check.negated);
    CHECK_EQ(as_column(*check.operand).name, std::string{"name"});
}

/// LIKE и NOT LIKE.
MINIDB_TEST(parser, select_where_like) {
    const auto statement = parse_ok("SELECT * FROM t WHERE name LIKE 'A%';");
    const auto& like = as_binary(*as_select(*statement).where);
    CHECK(like.op == BinaryExpr::Op::Like);
    CHECK_EQ(as_literal(*like.right).value.as_varchar(), std::string{"A%"});

    const auto negated = parse_ok("SELECT * FROM t WHERE name NOT LIKE 'A%';");
    CHECK(as_binary(*as_select(*negated).where).op == BinaryExpr::Op::NotLike);
}

/// COUNT(*) — вызов функции со звёздочкой.
MINIDB_TEST(parser, select_count_star) {
    const auto statement = parse_ok("SELECT COUNT(*) FROM t;");
    const auto& function = as_function(*as_select(*statement).items[0].expr);
    CHECK_EQ(function.name, std::string{"COUNT"});
    CHECK_TRUE(function.star);
    CHECK_TRUE(function.args.empty());
}

/// Вызов функции с аргументом.
MINIDB_TEST(parser, select_function_argument) {
    const auto statement = parse_ok("SELECT LOWER(name) FROM t;");
    const auto& function = as_function(*as_select(*statement).items[0].expr);
    CHECK_EQ(function.name, std::string{"LOWER"});
    CHECK_EQ(function.args.size(), std::size_t{1});
    CHECK_EQ(as_column(*function.args[0]).name, std::string{"name"});
}

/// Унарный минус и остаток от деления.
MINIDB_TEST(parser, select_unary_minus_and_modulo) {
    const auto unary_statement = parse_ok("SELECT -5;");
    const auto& unary = as_unary(*as_select(*unary_statement).items[0].expr);
    CHECK(unary.op == UnaryExpr::Op::Minus);

    const auto mod_statement = parse_ok("SELECT 10 % 3;");
    CHECK(as_binary(*as_select(*mod_statement).items[0].expr).op == BinaryExpr::Op::Mod);
}

/// Скобки меняют порядок операций.
MINIDB_TEST(parser, select_parentheses) {
    const auto statement = parse_ok("SELECT (1+2)*3;");
    const auto& multiply = as_binary(*as_select(*statement).items[0].expr);
    CHECK(multiply.op == BinaryExpr::Op::Mul);
    CHECK(as_binary(*multiply.left).op == BinaryExpr::Op::Add);
}

/// Литералы TRUE, FALSE и NULL.
MINIDB_TEST(parser, select_bool_and_null_literals) {
    const auto statement = parse_ok("SELECT TRUE, FALSE, NULL;");
    const auto& select = as_select(*statement);
    CHECK_EQ(select.items.size(), std::size_t{3});
    CHECK_TRUE(as_literal(*select.items[0].expr).value.as_bool());
    CHECK_FALSE(as_literal(*select.items[1].expr).value.as_bool());
    CHECK_TRUE(as_literal(*select.items[2].expr).value.is_null());
}

/// Строка с кириллицей.
MINIDB_TEST(parser, select_cyrillic_string) {
    const auto statement = parse_ok("SELECT 'Анна';");
    const auto& literal = as_literal(*as_select(*statement).items[0].expr);
    CHECK_EQ(literal.value.as_varchar(), std::string{"Анна"});
}

/// CREATE TABLE: колонки и типы.
MINIDB_TEST(parser, create_table_simple) {
    const auto statement = parse_ok("CREATE TABLE t (id INT, name VARCHAR(50));");
    const auto& create = as_create(*statement);
    CHECK_EQ(create.table, std::string{"t"});
    CHECK_EQ(create.columns.size(), std::size_t{2});
    CHECK_EQ(create.columns[0].name, std::string{"id"});
    CHECK_EQ(create.columns[0].type, minidb::TypeId::Int);
    CHECK_EQ(create.columns[1].type, minidb::TypeId::Varchar);
    CHECK_EQ(create.columns[1].varchar_length, std::size_t{50});
}

/// Все поддерживаемые типы данных.
MINIDB_TEST(parser, create_table_all_types) {
    const auto statement =
        parse_ok("CREATE TABLE t (a INT, b BIGINT, c DOUBLE, d BOOL, e VARCHAR(10));");
    const auto& create = as_create(*statement);
    CHECK_EQ(create.columns.size(), std::size_t{5});
    CHECK_EQ(create.columns[0].type, minidb::TypeId::Int);
    CHECK_EQ(create.columns[1].type, minidb::TypeId::BigInt);
    CHECK_EQ(create.columns[2].type, minidb::TypeId::Double);
    CHECK_EQ(create.columns[3].type, minidb::TypeId::Bool);
    CHECK_EQ(create.columns[4].type, minidb::TypeId::Varchar);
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

/// DEFAULT со значением.
MINIDB_TEST(parser, create_table_default_value) {
    const auto statement = parse_ok("CREATE TABLE t (age INT DEFAULT 18);");
    const auto& column = as_create(*statement).columns[0];
    CHECK_TRUE(column.has_default);
    CHECK(column.default_value != nullptr);
    CHECK_EQ(as_literal(*column.default_value).value.as_int(), std::int32_t{18});
}

/// PRIMARY KEY уровня таблицы.
MINIDB_TEST(parser, create_table_table_primary_key) {
    const auto statement = parse_ok("CREATE TABLE t (id INT, name VARCHAR(10), PRIMARY KEY (id));");
    const auto& create = as_create(*statement);
    CHECK_EQ(create.columns.size(), std::size_t{2});
    CHECK_TRUE(create.columns[0].primary_key);
    CHECK_TRUE(create.columns[0].not_null);
}

/// INSERT одной строки.
MINIDB_TEST(parser, insert_single_row) {
    const auto statement = parse_ok("INSERT INTO t VALUES (1, 'a');");
    const auto& insert = as_insert(*statement);
    CHECK_EQ(insert.table, std::string{"t"});
    CHECK_EQ(insert.rows.size(), std::size_t{1});
    CHECK_EQ(insert.rows[0].size(), std::size_t{2});
    CHECK_EQ(as_literal(*insert.rows[0][0]).value.as_int(), std::int32_t{1});
    CHECK_EQ(as_literal(*insert.rows[0][1]).value.as_varchar(), std::string{"a"});
}

/// INSERT нескольких строк со списком колонок.
MINIDB_TEST(parser, insert_multi_row_with_columns) {
    const auto statement = parse_ok(
        "INSERT INTO t (id, name) VALUES (1, 'a'), (2, 'b');");
    const auto& insert = as_insert(*statement);
    CHECK_EQ(insert.columns.size(), std::size_t{2});
    CHECK_EQ(insert.columns[0], std::string{"id"});
    CHECK_EQ(insert.columns[1], std::string{"name"});
    CHECK_EQ(insert.rows.size(), std::size_t{2});
    CHECK_EQ(as_literal(*insert.rows[1][0]).value.as_int(), std::int32_t{2});
}

/// В INSERT можно писать выражения.
MINIDB_TEST(parser, insert_expression_values) {
    const auto statement = parse_ok("INSERT INTO t VALUES (1+2, -3);");
    const auto& row = as_insert(*statement).rows[0];
    CHECK(as_binary(*row[0]).op == BinaryExpr::Op::Add);
    CHECK(as_unary(*row[1]).op == UnaryExpr::Op::Minus);
}

/// Разбор скрипта из двух инструкций.
MINIDB_TEST(parser, script_two_statements) {
    auto result = Parser::parse_script("SELECT 1; SELECT 2;");
    CHECK_TRUE(result.ok());
    CHECK_EQ(result.value().size(), std::size_t{2});
}

/// Пустой скрипт и скрипт из комментария.
MINIDB_TEST(parser, script_empty_and_comment_only) {
    auto empty = Parser::parse_script("");
    CHECK_TRUE(empty.ok());
    CHECK_TRUE(empty.value().empty());

    auto comment = Parser::parse_script("-- только комментарий\n");
    CHECK_TRUE(comment.ok());
    CHECK_TRUE(comment.value().empty());
}

/// Ошибка: пропущен тип колонки.
MINIDB_TEST(parser, create_table_missing_type) {
    const auto status = parse_error("CREATE TABLE t (id);");
    CHECK_EQ(status.code(), StatusCode::ParseError);
    CHECK(status.message().find("тип данных") != std::string_view::npos);
}

/// Ошибка: таблица без колонок.
MINIDB_TEST(parser, create_table_empty_columns) {
    const auto status = parse_error("CREATE TABLE t ();");
    CHECK(status.message().find("хотя бы одну колонку") != std::string_view::npos);
}

/// Ошибка: недопустимая длина VARCHAR.
MINIDB_TEST(parser, create_table_bad_varchar_length) {
    const auto status = parse_error("CREATE TABLE t (name VARCHAR(0));");
    CHECK(status.message().find("длина VARCHAR") != std::string_view::npos);
}

/// Ошибка: в INSERT нет VALUES.
MINIDB_TEST(parser, insert_missing_values) {
    const auto status = parse_error("INSERT INTO t (id);");
    CHECK(status.message().find("VALUES") != std::string_view::npos);
}

/// Ошибка: пропущена точка с запятой.
MINIDB_TEST(parser, missing_semicolon) {
    const auto status = parse_error("SELECT 1");
    CHECK(status.message().find("';' в конце запроса") != std::string_view::npos);
}

/// Ошибка: лишний текст после инструкции.
MINIDB_TEST(parser, trailing_text_after_statement) {
    const auto status = parse_error("SELECT 1; SELECT 2;");
    CHECK(status.message().find("конец запроса") != std::string_view::npos);
}

/// Ошибка: неизвестная инструкция.
MINIDB_TEST(parser, unknown_statement) {
    const auto status = parse_error("GRANT ALL ON t;");
    CHECK(status.message().find("UPDATE, DELETE, EXPLAIN") != std::string_view::npos);
    CHECK(status.message().find("ROLLBACK или CHECKPOINT") != std::string_view::npos);
}

/// Ошибка: неожиданное ключевое слово вместо выражения.
MINIDB_TEST(parser, select_missing_expression) {
    const auto status = parse_error("SELECT FROM t;");
    CHECK(status.message().find("ожидалось выражение") != std::string_view::npos);
}

/// Ошибка содержит строку, позицию и подсветку `^`.
MINIDB_TEST(parser, error_has_position_and_caret) {
    const auto status = parse_error("SELECT * FROM;");
    CHECK(status.message().find("строка 1") != std::string_view::npos);
    CHECK(status.message().find("позиция 14") != std::string_view::npos);
    CHECK(status.message().find("^") != std::string_view::npos);
}

/// DROP TABLE разбирается в отдельную инструкцию.
MINIDB_TEST(parser, drop_table_statement) {
    const auto statement = parse_ok("DROP TABLE users;");
    CHECK(statement->kind() == StatementKind::DropTable);
    const auto& drop = dynamic_cast<const DropTableStmt&>(*statement);
    CHECK_EQ(drop.table, std::string{"users"});
}

/// DESCRIBE разбирается в отдельную инструкцию.
MINIDB_TEST(parser, describe_statement) {
    const auto statement = parse_ok("DESCRIBE users;");
    CHECK(statement->kind() == StatementKind::DescribeTable);
    const auto& describe = dynamic_cast<const DescribeStmt&>(*statement);
    CHECK_EQ(describe.table, std::string{"users"});
}

/// Короткая форма DESC работает как DESCRIBE.
MINIDB_TEST(parser, desc_short_form) {
    const auto statement = parse_ok("DESC users;");
    CHECK(statement->kind() == StatementKind::DescribeTable);
    CHECK_EQ(dynamic_cast<const DescribeStmt&>(*statement).table, std::string{"users"});
}

/// Ошибка: после DROP ожидается TABLE.
MINIDB_TEST(parser, drop_requires_table_keyword) {
    const auto status = parse_error("DROP users;");
    CHECK(status.message().find("TABLE") != std::string_view::npos);
}

/// Ошибка: после DESCRIBE ожидается имя таблицы.
MINIDB_TEST(parser, describe_requires_table_name) {
    const auto status = parse_error("DESCRIBE;");
    CHECK(status.message().find("имя таблицы") != std::string_view::npos);
}

/// Ошибка: DROP TABLE без точки с запятой.
MINIDB_TEST(parser, drop_requires_semicolon) {
    const auto status = parse_error("DROP TABLE users");
    CHECK(status.message().find("';' в конце запроса") != std::string_view::npos);
}
