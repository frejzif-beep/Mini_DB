// MiniDB — вычисление константных выражений
//
//  Используется для DEFAULT в CREATE TABLE и для значений INSERT:
//  поддерживаются литералы, NULL, унарные +/-, NOT и арифметика.
//  Ссылки на колонки и вызовы функций запрещены.

#pragma once

#include "minidb/common/result.hpp"
#include "minidb/common/value.hpp"
#include "minidb/sql/ast.hpp"

namespace minidb::exec {

/// Вычислить константное выражение.
[[nodiscard]] Result<Value> evaluate_constant(const sql::Expr& expression);

}  // namespace minidb::exec
