// MiniDB — семантический анализ выражений
//
//  Проверяет, что все колонки существуют, квалификаторы таблиц совпадают,
//  функции известны, а арифметика применяется к числам. Возвращает понятные
//  ошибки E-COL-01/E-TYPE-01/E-INT-02 до начала выполнения запроса.

#pragma once

#include "minidb/common/result.hpp"
#include "minidb/common/type_id.hpp"
#include "minidb/exec/expression_evaluator.hpp"
#include "minidb/sql/ast.hpp"

namespace minidb::exec {

/// Проверка выражений по схеме строки.
class Binder {
public:
    /// Проверить выражение и вернуть его тип (Invalid для NULL/неизвестного).
    [[nodiscard]] static Result<TypeId> infer_type(const sql::Expr& expression,
                                                   const RowContext& context);

    /// Проверить выражение; при ошибке вернуть Status.
    [[nodiscard]] static Status bind_expression(const sql::Expr& expression,
                                                const RowContext& context);

    /// Проверить WHERE (nullptr допустим).
    [[nodiscard]] static Status bind_where(const sql::Expr* expression,
                                           const RowContext& context);
};

}  // namespace minidb::exec
