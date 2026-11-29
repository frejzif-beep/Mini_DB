// MiniDB — вычисление выражений над строкой
//
//  Вычисляет AST-выражение в контексте одной строки: колонки, литералы,
//  арифметика, сравнения, трёхзначная логика SQL, IS NULL, LIKE, IN,
//  BETWEEN и простые функции (LOWER, UPPER, LENGTH, ABS).

#pragma once

#include "minidb/catalog/schema.hpp"
#include "minidb/common/result.hpp"
#include "minidb/common/value.hpp"
#include "minidb/sql/ast.hpp"

#include <optional>
#include <string>
#include <vector>

namespace minidb::exec {

/// Одна строка значений в порядке колонок схемы.
using Row = std::vector<Value>;

/// Контекст строки: схема и имя/алиас таблицы для `t.col`.
struct RowContext {
    const Schema* schema = nullptr;
    std::string table;
    std::string alias;
};

/// Вычислить выражение над строкой.
[[nodiscard]] Result<Value> evaluate_expression(const sql::Expr& expression,
                                                const Row& row,
                                                const RowContext& context);

/// Вычислить предикат: true / false / NULL (std::nullopt).
[[nodiscard]] Result<std::optional<bool>> evaluate_truth(const sql::Expr& expression,
                                                         const Row& row,
                                                         const RowContext& context);

/// Превратить значение в SQL-истину: NULL -> nullopt, числа -> != 0.
[[nodiscard]] Result<std::optional<bool>> value_truth(const Value& value);

/// Текстовое представление выражения для заголовков и EXPLAIN.
[[nodiscard]] std::string format_expression(const sql::Expr& expression);

/// Проверка строки на SQL-шаблон `%` и `_` (с учётом UTF-8).
[[nodiscard]] bool like_match(std::string_view text, std::string_view pattern);

}  // namespace minidb::exec
