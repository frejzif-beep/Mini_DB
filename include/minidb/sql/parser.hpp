// MiniDB — синтаксический анализатор SQL
//
//  Рекурсивный спуск: строит AST для CREATE TABLE, INSERT и SELECT (базовый),
//  разбирает выражения с приоритетами (OR, AND, NOT, сравнения, + - * / %,
//  унарные операции, скобки, вызовы функций). Ошибка содержит код E-PARSE-01,
//  номер строки, позицию и подсветку `^` под местом ошибки.

#pragma once

#include "minidb/common/result.hpp"
#include "minidb/sql/ast.hpp"
#include "minidb/sql/lexer.hpp"
#include "minidb/sql/token.hpp"

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace minidb::sql {

/// Парсер SQL: один запрос или скрипт из нескольких запросов.
class Parser {
public:
    /// Разобрать ровно одну инструкцию (завершается `;`, после неё допустим только конец).
    [[nodiscard]] static Result<StatementPtr> parse(std::string_view source);

    /// Разобрать скрипт: ноль или несколько инструкций, разделённых `;`.
    [[nodiscard]] static Result<std::vector<StatementPtr>> parse_script(std::string_view source);

private:
    /// Создать парсер и сразу выполнить лексический анализ.
    explicit Parser(std::string_view source);

    /// Разобрать одну инструкцию, не проверяя хвост после `;`.
    [[nodiscard]] Result<StatementPtr> parse_statement();

    /// Разобрать CREATE TABLE.
    [[nodiscard]] Result<StatementPtr> parse_create_table();

    /// Разобрать DROP TABLE.
    [[nodiscard]] Result<StatementPtr> parse_drop_table();

    /// Разобрать CREATE [UNIQUE] INDEX (INDEX уже прочитан).
    [[nodiscard]] Result<StatementPtr> parse_create_index(bool unique);

    /// Разобрать DROP INDEX (INDEX уже прочитан).
    [[nodiscard]] Result<StatementPtr> parse_drop_index();

    /// Разобрать DESCRIBE / DESC.
    [[nodiscard]] Result<StatementPtr> parse_describe();

    /// Разобрать INSERT.
    [[nodiscard]] Result<StatementPtr> parse_insert();

    /// Разобрать UPDATE.
    [[nodiscard]] Result<StatementPtr> parse_update();

    /// Разобрать DELETE.
    [[nodiscard]] Result<StatementPtr> parse_delete();

    /// Разобрать EXPLAIN.
    [[nodiscard]] Result<StatementPtr> parse_explain();

    /// Разобрать SELECT.
    [[nodiscard]] Result<StatementPtr> parse_select();

    /// Разобрать хвост SELECT: ORDER BY, LIMIT, OFFSET.
    [[nodiscard]] Status parse_select_tail(SelectStmt& statement);

    /// Разобрать список элементов SELECT.
    [[nodiscard]] Result<SelectItem> parse_select_item();

    /// Разобрать выражение целиком (нижний уровень — OR).
    [[nodiscard]] Result<ExprPtr> parse_expression();

    /// OR: `a OR b`.
    [[nodiscard]] Result<ExprPtr> parse_or();

    /// AND: `a AND b`.
    [[nodiscard]] Result<ExprPtr> parse_and();

    /// NOT: `NOT a`.
    [[nodiscard]] Result<ExprPtr> parse_not();

    /// Сравнения, IS [NOT] NULL, [NOT] LIKE.
    [[nodiscard]] Result<ExprPtr> parse_comparison();

    /// Сложение и вычитание.
    [[nodiscard]] Result<ExprPtr> parse_additive();

    /// Умножение, деление и остаток.
    [[nodiscard]] Result<ExprPtr> parse_multiplicative();

    /// Унарные плюс и минус.
    [[nodiscard]] Result<ExprPtr> parse_unary();

    /// Первичное выражение: литерал, колонка, функция, скобки.
    [[nodiscard]] Result<ExprPtr> parse_primary();

    /// Разобрать тип данных после имени колонки.
    [[nodiscard]] Result<ColumnDef> parse_column_definition();

    /// Текущий токен (с заглядыванием вперёд).
    [[nodiscard]] const Token& peek(std::size_t ahead = 0) const;

    /// Взять текущий токен и перейти к следующему.
    const Token& advance();

    /// Совпадает ли текущий токен с указанным видом.
    [[nodiscard]] bool check(TokenType type) const;

    /// Если текущий токен нужного вида — взять его и вернуть true.
    bool match(TokenType type);

    /// Потребовать токен указанного вида; иначе ошибка с описанием ожидаемого.
    [[nodiscard]] Result<const Token*> expect(TokenType type, std::string_view expected);

    /// Сформировать ошибку в позиции токена.
    [[nodiscard]] Status error_at(const Token& token, std::string message) const;

    /// Ошибка "ожидалось ..., получено ...".
    [[nodiscard]] Status unexpected(const Token& token, std::string_view expected) const;

    std::string_view source_;
    std::vector<Token> tokens_;
    std::size_t index_ = 0;
    Status lex_status_;
};

}  // namespace minidb::sql
