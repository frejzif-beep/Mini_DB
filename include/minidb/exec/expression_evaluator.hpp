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
#include <unordered_map>
#include <vector>

namespace minidb::exec {

/// Одна строка значений в порядке колонок схемы.
using Row = std::vector<Value>;

/// Источник колонок в объединённой строке (одна таблица JOIN).
struct RowSource {
    const Schema* schema = nullptr;
    std::string table;
    std::string alias;
    std::size_t offset = 0;  ///< смещение колонок источника в объединённой строке
};

/// Контекст строки: одна схема или несколько источников (JOIN).
struct RowContext {
    const Schema* schema = nullptr;
    std::string table;
    std::string alias;
    const std::vector<RowSource>* sources = nullptr;  ///< задано для JOIN
};

/// Найденная колонка: описание и позиция в строке.
struct ResolvedColumn {
    const Column* column = nullptr;
    std::size_t index = 0;
};

/// Найти колонку в контексте строки (с учётом квалификатора и JOIN).
[[nodiscard]] Result<ResolvedColumn> resolve_column(const sql::ColumnRefExpr& reference,
                                                    const RowContext& context);

/// Значения агрегатов, вычисленные для одной группы.
using AggregateValues = std::unordered_map<const sql::Expr*, Value>;

/// Вычислить выражение над строкой.
[[nodiscard]] Result<Value> evaluate_expression(const sql::Expr& expression,
                                                const Row& row,
                                                const RowContext& context,
                                                const AggregateValues* aggregates = nullptr);

/// Вычислить предикат: true / false / NULL (std::nullopt).
[[nodiscard]] Result<std::optional<bool>> evaluate_truth(const sql::Expr& expression,
                                                         const Row& row,
                                                         const RowContext& context,
                                                         const AggregateValues* aggregates = nullptr);

/// Превратить значение в SQL-истину: NULL -> nullopt, числа -> != 0.
[[nodiscard]] Result<std::optional<bool>> value_truth(const Value& value);

/// Текстовое представление выражения для заголовков и EXPLAIN.
[[nodiscard]] std::string format_expression(const sql::Expr& expression);

/// Проверка строки на SQL-шаблон `%` и `_` (с учётом UTF-8).
[[nodiscard]] bool like_match(std::string_view text, std::string_view pattern);

}  // namespace minidb::exec
