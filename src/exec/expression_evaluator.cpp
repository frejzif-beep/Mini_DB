// MiniDB — реализация вычисления выражений
//
//  Выражение вычисляется над одной строкой. NULL распространяется по
//  SQL-правилам: арифметика и сравнения с NULL дают NULL, AND/OR используют
//  трёхзначную логику. LIKE учитывает UTF-8, IN и BETWEEN — списки и диапазоны.

#include "minidb/exec/expression_evaluator.hpp"

#include "minidb/common/string_utils.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <limits>
#include <utility>

namespace minidb::exec {
namespace {

/// Ошибка «колонка не найдена».
Status column_not_found(std::string_view name) {
    return Status::error(StatusCode::ColumnNotFound,
                         std::format("колонка \"{}\" не найдена", name));
}

/// Проверить, является ли имя агрегатной функцией.
bool is_aggregate_name(std::string_view name) noexcept {
    return iequals(name, "COUNT") || iequals(name, "SUM") || iequals(name, "AVG") ||
           iequals(name, "MIN") || iequals(name, "MAX");
}

}  // namespace

/// Найти колонку в контексте строки (с учётом квалификатора и JOIN).
Result<ResolvedColumn> resolve_column(const sql::ColumnRefExpr& reference,
                                      const RowContext& context) {
    if (context.sources != nullptr) {
        if (!reference.table.empty()) {
            for (const RowSource& source : *context.sources) {
                if (!iequals(reference.table, source.table) &&
                    !iequals(reference.table, source.alias)) {
                    continue;
                }
                if (source.schema == nullptr) {
                    return Status::error(StatusCode::Internal, "не задана схема источника");
                }
                const auto index = source.schema->index_of(reference.name);
                if (!index.has_value()) {
                    return column_not_found(reference.name);
                }
                return ResolvedColumn{&source.schema->at(*index), source.offset + *index};
            }
            return Status::error(
                StatusCode::ColumnNotFound,
                std::format("таблица \"{}\" не найдена в FROM/JOIN", reference.table));
        }

        const Column* found = nullptr;
        std::size_t found_index = 0;
        std::size_t matches = 0;
        for (const RowSource& source : *context.sources) {
            if (source.schema == nullptr) {
                continue;
            }
            const auto index = source.schema->index_of(reference.name);
            if (!index.has_value()) {
                continue;
            }
            ++matches;
            found = &source.schema->at(*index);
            found_index = source.offset + *index;
        }
        if (matches == 0) {
            return column_not_found(reference.name);
        }
        if (matches > 1) {
            return Status::error(StatusCode::ColumnNotFound,
                                 std::format("колонка \"{}\" неоднозначна: укажите таблицу",
                                             reference.name));
        }
        return ResolvedColumn{found, found_index};
    }

    if (context.schema == nullptr) {
        return Status::error(StatusCode::Internal, "не задана схема строки");
    }
    if (!reference.table.empty() && !iequals(reference.table, context.table) &&
        !iequals(reference.table, context.alias)) {
        return Status::error(
            StatusCode::ColumnNotFound,
            std::format("таблица \"{}\" не совпадает с текущей строкой", reference.table));
    }
    const auto index = context.schema->index_of(reference.name);
    if (!index.has_value()) {
        return column_not_found(reference.name);
    }
    return ResolvedColumn{&context.schema->at(*index), *index};
}

namespace {

/// Символ бинарной операции для текста выражения.
std::string_view binary_symbol(sql::BinaryExpr::Op op) noexcept {
    switch (op) {
        case sql::BinaryExpr::Op::Add: return "+";
        case sql::BinaryExpr::Op::Sub: return "-";
        case sql::BinaryExpr::Op::Mul: return "*";
        case sql::BinaryExpr::Op::Div: return "/";
        case sql::BinaryExpr::Op::Mod: return "%";
        case sql::BinaryExpr::Op::Eq: return "=";
        case sql::BinaryExpr::Op::NotEq: return "<>";
        case sql::BinaryExpr::Op::Lt: return "<";
        case sql::BinaryExpr::Op::LtEq: return "<=";
        case sql::BinaryExpr::Op::Gt: return ">";
        case sql::BinaryExpr::Op::GtEq: return ">=";
        case sql::BinaryExpr::Op::And: return "AND";
        case sql::BinaryExpr::Op::Or: return "OR";
        case sql::BinaryExpr::Op::Like: return "LIKE";
        case sql::BinaryExpr::Op::NotLike: return "NOT LIKE";
    }
    return "?";
}

/// Привести ASCII к верхнему регистру.
std::string to_upper_ascii(std::string_view text) {
    std::string result;
    result.reserve(text.size());
    for (const char c : text) {
        result += (c >= 'a' && c <= 'z') ? static_cast<char>(c - 'a' + 'A') : c;
    }
    return result;
}

/// Разбить UTF-8 строку на кодовые точки (string_view на исходные байты).
std::vector<std::string_view> utf8_codepoints(std::string_view text) {
    std::vector<std::string_view> result;
    std::size_t i = 0;
    while (i < text.size()) {
        const auto first = static_cast<unsigned char>(text[i]);
        std::size_t length = 1;
        if ((first & 0xE0u) == 0xC0u) {
            length = 2;
        } else if ((first & 0xF0u) == 0xE0u) {
            length = 3;
        } else if ((first & 0xF8u) == 0xF0u) {
            length = 4;
        }
        if (i + length > text.size()) {
            length = 1;
        }
        result.push_back(text.substr(i, length));
        i += length;
    }
    return result;
}

/// Арифметика над двумя значениями.
Result<Value> eval_arithmetic(sql::BinaryExpr::Op op, const Value& left, const Value& right) {
    if (left.is_null() || right.is_null()) {
        return Value::null();
    }
    if (!is_numeric(left.type()) || !is_numeric(right.type())) {
        return Status::error(StatusCode::TypeMismatch,
                             std::format("операция {} применима только к числам",
                                         binary_symbol(op)));
    }

    const bool integer_math = is_integer(left.type()) && is_integer(right.type());
    if (integer_math) {
        const std::int64_t lhs =
            left.type() == TypeId::Int ? left.as_int() : left.as_bigint();
        const std::int64_t rhs =
            right.type() == TypeId::Int ? right.as_int() : right.as_bigint();
        switch (op) {
            case sql::BinaryExpr::Op::Add:
                return Value::make_bigint(lhs + rhs);
            case sql::BinaryExpr::Op::Sub:
                return Value::make_bigint(lhs - rhs);
            case sql::BinaryExpr::Op::Mul:
                return Value::make_bigint(lhs * rhs);
            case sql::BinaryExpr::Op::Div:
                if (rhs == 0) {
                    return Status::error(StatusCode::ConstraintViolation, "деление на ноль");
                }
                return Value::make_bigint(lhs / rhs);
            case sql::BinaryExpr::Op::Mod:
                if (rhs == 0) {
                    return Status::error(StatusCode::ConstraintViolation,
                                         "остаток от деления на ноль");
                }
                return Value::make_bigint(lhs % rhs);
            default:
                break;
        }
    }

    const double lhs = left.as_double();
    const double rhs = right.as_double();
    switch (op) {
        case sql::BinaryExpr::Op::Add:
            return Value::make_double(lhs + rhs);
        case sql::BinaryExpr::Op::Sub:
            return Value::make_double(lhs - rhs);
        case sql::BinaryExpr::Op::Mul:
            return Value::make_double(lhs * rhs);
        case sql::BinaryExpr::Op::Div:
            if (rhs == 0.0) {
                return Status::error(StatusCode::ConstraintViolation, "деление на ноль");
            }
            return Value::make_double(lhs / rhs);
        case sql::BinaryExpr::Op::Mod:
            return Status::error(StatusCode::TypeMismatch,
                                 "остаток от деления доступен только для целых чисел");
        default:
            break;
    }
    return Status::error(StatusCode::Internal, "неизвестная арифметическая операция");
}

/// Сравнение двух значений.
Result<Value> eval_comparison(sql::BinaryExpr::Op op, const Value& left, const Value& right) {
    if (left.is_null() || right.is_null()) {
        return Value::null();
    }
    const auto ordering = left.compare(right);
    if (!ordering.has_value()) {
        return Value::null();
    }
    const int cmp = *ordering;
    bool result = false;
    switch (op) {
        case sql::BinaryExpr::Op::Eq: result = cmp == 0; break;
        case sql::BinaryExpr::Op::NotEq: result = cmp != 0; break;
        case sql::BinaryExpr::Op::Lt: result = cmp < 0; break;
        case sql::BinaryExpr::Op::LtEq: result = cmp <= 0; break;
        case sql::BinaryExpr::Op::Gt: result = cmp > 0; break;
        case sql::BinaryExpr::Op::GtEq: result = cmp >= 0; break;
        default:
            return Status::error(StatusCode::Internal, "неизвестная операция сравнения");
    }
    return Value::make_bool(result);
}

/// LIKE / NOT LIKE.
Result<Value> eval_like(const Value& left, const Value& right, bool negated) {
    if (left.is_null() || right.is_null()) {
        return Value::null();
    }
    const std::string text = left.type() == TypeId::Varchar ? left.as_varchar() : left.to_string();
    const std::string pattern =
        right.type() == TypeId::Varchar ? right.as_varchar() : right.to_string();
    const bool matched = like_match(text, pattern);
    return Value::make_bool(negated ? !matched : matched);
}

/// Вызов простой скалярной функции.
Result<Value> eval_function(const sql::FunctionCallExpr& call, const Row& row,
                            const RowContext& context, const AggregateValues* aggregates) {
    if (call.star) {
        return Status::error(StatusCode::InvalidArgument,
                             std::format("функция {} не принимает *", call.name));
    }

    std::vector<Value> args;
    args.reserve(call.args.size());
    for (const sql::ExprPtr& argument : call.args) {
        auto value = evaluate_expression(*argument, row, context, aggregates);
        if (!value.ok()) {
            return value.status();
        }
        args.push_back(std::move(value).value());
    }

    if (iequals(call.name, "LOWER") || iequals(call.name, "UPPER")) {
        if (args.size() != 1) {
            return Status::error(StatusCode::InvalidArgument,
                                 std::format("{} ожидает один аргумент", call.name));
        }
        if (args[0].is_null()) {
            return Value::null();
        }
        const std::string text =
            args[0].type() == TypeId::Varchar ? args[0].as_varchar() : args[0].to_string();
        return Value::make_varchar(iequals(call.name, "LOWER") ? to_lower_ascii(text)
                                                               : to_upper_ascii(text));
    }
    if (iequals(call.name, "LENGTH")) {
        if (args.size() != 1) {
            return Status::error(StatusCode::InvalidArgument,
                                 "LENGTH ожидает один аргумент");
        }
        if (args[0].is_null()) {
            return Value::null();
        }
        const std::string text =
            args[0].type() == TypeId::Varchar ? args[0].as_varchar() : args[0].to_string();
        return Value::make_int(static_cast<std::int32_t>(utf8_length(text)));
    }
    if (iequals(call.name, "ABS")) {
        if (args.size() != 1) {
            return Status::error(StatusCode::InvalidArgument, "ABS ожидает один аргумент");
        }
        if (args[0].is_null()) {
            return Value::null();
        }
        if (args[0].type() == TypeId::Int) {
            return Value::make_int(std::abs(args[0].as_int()));
        }
        if (args[0].type() == TypeId::BigInt) {
            return Value::make_bigint(std::abs(args[0].as_bigint()));
        }
        if (args[0].type() == TypeId::Double) {
            return Value::make_double(std::abs(args[0].as_double()));
        }
        return Status::error(StatusCode::TypeMismatch, "ABS применим только к числам");
    }

    return Status::error(StatusCode::NotImplemented,
                         std::format("функция {} пока не поддерживается", call.name));
}

}  // namespace

/// Превратить значение в SQL-истину.
Result<std::optional<bool>> value_truth(const Value& value) {
    if (value.is_null()) {
        return std::optional<bool>{};
    }
    if (value.type() == TypeId::Bool) {
        return std::optional<bool>{value.as_bool()};
    }
    if (is_numeric(value.type())) {
        return std::optional<bool>{value.as_double() != 0.0};
    }
    if (value.type() == TypeId::Varchar) {
        auto cast = value.cast_to(TypeId::Bool);
        if (!cast.ok()) {
            return cast.status();
        }
        return std::optional<bool>{cast.value().as_bool()};
    }
    return Status::error(StatusCode::TypeMismatch, "значение нельзя использовать как условие");
}

/// Вычислить предикат.
Result<std::optional<bool>> evaluate_truth(const sql::Expr& expression, const Row& row,
                                           const RowContext& context,
                                           const AggregateValues* aggregates) {
    auto value = evaluate_expression(expression, row, context, aggregates);
    if (!value.ok()) {
        return value.status();
    }
    return value_truth(value.value());
}

/// Вычислить выражение над строкой.
Result<Value> evaluate_expression(const sql::Expr& expression, const Row& row,
                                  const RowContext& context,
                                  const AggregateValues* aggregates) {
    if (aggregates != nullptr) {
        const auto found = aggregates->find(&expression);
        if (found != aggregates->end()) {
            return found->second;
        }
    }

    switch (expression.kind()) {
        case sql::ExprKind::Literal:
            return static_cast<const sql::LiteralExpr&>(expression).value;

        case sql::ExprKind::ColumnRef: {
            const auto& reference = static_cast<const sql::ColumnRefExpr&>(expression);
            auto resolved = resolve_column(reference, context);
            if (!resolved.ok()) {
                return resolved.status();
            }
            if (resolved.value().index >= row.size()) {
                return Status::error(StatusCode::Internal,
                                     "строка короче схемы при вычислении выражения");
            }
            return row[resolved.value().index];
        }

        case sql::ExprKind::Unary: {
            const auto& unary = static_cast<const sql::UnaryExpr&>(expression);
            auto operand = evaluate_expression(*unary.operand, row, context, aggregates);
            if (!operand.ok()) {
                return operand.status();
            }
            switch (unary.op) {
                case sql::UnaryExpr::Op::Plus:
                    if (operand.value().is_null()) {
                        return Value::null();
                    }
                    if (!is_numeric(operand.value().type())) {
                        return Status::error(StatusCode::TypeMismatch,
                                             "унарный плюс применим только к числам");
                    }
                    return operand.value();
                case sql::UnaryExpr::Op::Minus:
                    if (operand.value().is_null()) {
                        return Value::null();
                    }
                    if (operand.value().type() == TypeId::Int) {
                        return Value::make_int(-operand.value().as_int());
                    }
                    if (operand.value().type() == TypeId::BigInt) {
                        return Value::make_bigint(-operand.value().as_bigint());
                    }
                    if (operand.value().type() == TypeId::Double) {
                        return Value::make_double(-operand.value().as_double());
                    }
                    return Status::error(StatusCode::TypeMismatch,
                                         "унарный минус применим только к числам");
                case sql::UnaryExpr::Op::Not: {
                    auto truth = value_truth(operand.value());
                    if (!truth.ok()) {
                        return truth.status();
                    }
                    if (!truth.value().has_value()) {
                        return Value::null();
                    }
                    return Value::make_bool(!*truth.value());
                }
            }
            break;
        }

        case sql::ExprKind::Binary: {
            const auto& binary = static_cast<const sql::BinaryExpr&>(expression);

            if (binary.op == sql::BinaryExpr::Op::And ||
                binary.op == sql::BinaryExpr::Op::Or) {
                auto left = evaluate_truth(*binary.left, row, context, aggregates);
                if (!left.ok()) {
                    return left.status();
                }
                if (binary.op == sql::BinaryExpr::Op::And && left.value().has_value() &&
                    !*left.value()) {
                    return Value::make_bool(false);
                }
                if (binary.op == sql::BinaryExpr::Op::Or && left.value().has_value() &&
                    *left.value()) {
                    return Value::make_bool(true);
                }

                auto right = evaluate_truth(*binary.right, row, context, aggregates);
                if (!right.ok()) {
                    return right.status();
                }
                if (binary.op == sql::BinaryExpr::Op::And) {
                    if (right.value().has_value() && !*right.value()) {
                        return Value::make_bool(false);
                    }
                    if (left.value().has_value() && right.value().has_value()) {
                        return Value::make_bool(true);
                    }
                    return Value::null();
                }
                if (right.value().has_value() && *right.value()) {
                    return Value::make_bool(true);
                }
                if (left.value().has_value() && right.value().has_value()) {
                    return Value::make_bool(false);
                }
                return Value::null();
            }

            auto left = evaluate_expression(*binary.left, row, context, aggregates);
            if (!left.ok()) {
                return left.status();
            }
            auto right = evaluate_expression(*binary.right, row, context, aggregates);
            if (!right.ok()) {
                return right.status();
            }

            switch (binary.op) {
                case sql::BinaryExpr::Op::Add:
                case sql::BinaryExpr::Op::Sub:
                case sql::BinaryExpr::Op::Mul:
                case sql::BinaryExpr::Op::Div:
                case sql::BinaryExpr::Op::Mod:
                    return eval_arithmetic(binary.op, left.value(), right.value());
                case sql::BinaryExpr::Op::Eq:
                case sql::BinaryExpr::Op::NotEq:
                case sql::BinaryExpr::Op::Lt:
                case sql::BinaryExpr::Op::LtEq:
                case sql::BinaryExpr::Op::Gt:
                case sql::BinaryExpr::Op::GtEq:
                    return eval_comparison(binary.op, left.value(), right.value());
                case sql::BinaryExpr::Op::Like:
                    return eval_like(left.value(), right.value(), false);
                case sql::BinaryExpr::Op::NotLike:
                    return eval_like(left.value(), right.value(), true);
                case sql::BinaryExpr::Op::And:
                case sql::BinaryExpr::Op::Or:
                    break;
            }
            break;
        }

        case sql::ExprKind::IsNull: {
            const auto& check = static_cast<const sql::IsNullExpr&>(expression);
            auto operand = evaluate_expression(*check.operand, row, context, aggregates);
            if (!operand.ok()) {
                return operand.status();
            }
            const bool is_null = operand.value().is_null();
            return Value::make_bool(check.negated ? !is_null : is_null);
        }

        case sql::ExprKind::In: {
            const auto& in = static_cast<const sql::InExpr&>(expression);
            auto operand = evaluate_expression(*in.operand, row, context, aggregates);
            if (!operand.ok()) {
                return operand.status();
            }
            if (operand.value().is_null()) {
                return Value::null();
            }

            bool found = false;
            bool has_null = false;
            for (const sql::ExprPtr& item : in.values) {
                auto value = evaluate_expression(*item, row, context, aggregates);
                if (!value.ok()) {
                    return value.status();
                }
                if (value.value().is_null()) {
                    has_null = true;
                    continue;
                }
                if (operand.value().equals(value.value())) {
                    found = true;
                    break;
                }
            }

            if (found) {
                return Value::make_bool(!in.negated);
            }
            if (has_null) {
                return Value::null();
            }
            return Value::make_bool(in.negated);
        }

        case sql::ExprKind::Between: {
            const auto& between = static_cast<const sql::BetweenExpr&>(expression);
            auto operand = evaluate_expression(*between.operand, row, context, aggregates);
            if (!operand.ok()) {
                return operand.status();
            }
            auto low = evaluate_expression(*between.low, row, context, aggregates);
            if (!low.ok()) {
                return low.status();
            }
            auto high = evaluate_expression(*between.high, row, context, aggregates);
            if (!high.ok()) {
                return high.status();
            }
            if (operand.value().is_null() || low.value().is_null() || high.value().is_null()) {
                return Value::null();
            }
            const auto low_cmp = operand.value().compare(low.value());
            const auto high_cmp = operand.value().compare(high.value());
            if (!low_cmp.has_value() || !high_cmp.has_value()) {
                return Value::null();
            }
            const bool inside = *low_cmp >= 0 && *high_cmp <= 0;
            return Value::make_bool(between.negated ? !inside : inside);
        }

        case sql::ExprKind::FunctionCall: {
            const auto& call = static_cast<const sql::FunctionCallExpr&>(expression);
            if (is_aggregate_name(call.name)) {
                return Status::error(
                    StatusCode::InvalidArgument,
                    std::format("агрегатная функция {} допустима только в SELECT/HAVING",
                                call.name));
            }
            return eval_function(call, row, context, aggregates);
        }
    }

    return Status::error(StatusCode::Internal, "неизвестный вид выражения");
}

/// Проверка строки на SQL-шаблон.
bool like_match(std::string_view text, std::string_view pattern) {
    const auto chars = utf8_codepoints(text);
    const auto parts = utf8_codepoints(pattern);

    std::vector<std::vector<bool>> dp(parts.size() + 1,
                                      std::vector<bool>(chars.size() + 1, false));
    dp[0][0] = true;

    for (std::size_t i = 1; i <= parts.size(); ++i) {
        if (parts[i - 1] == "%") {
            dp[i][0] = dp[i - 1][0];
            for (std::size_t j = 1; j <= chars.size(); ++j) {
                dp[i][j] = dp[i - 1][j] || dp[i][j - 1];
            }
        } else if (parts[i - 1] == "_") {
            for (std::size_t j = 1; j <= chars.size(); ++j) {
                dp[i][j] = dp[i - 1][j - 1];
            }
        } else {
            for (std::size_t j = 1; j <= chars.size(); ++j) {
                dp[i][j] = dp[i - 1][j - 1] && parts[i - 1] == chars[j - 1];
            }
        }
    }

    return dp[parts.size()][chars.size()];
}

/// Текстовое представление выражения.
std::string format_expression(const sql::Expr& expression) {
    switch (expression.kind()) {
        case sql::ExprKind::Literal:
            return static_cast<const sql::LiteralExpr&>(expression).value.to_sql_literal();
        case sql::ExprKind::ColumnRef: {
            const auto& reference = static_cast<const sql::ColumnRefExpr&>(expression);
            return reference.table.empty() ? reference.name
                                           : reference.table + "." + reference.name;
        }
        case sql::ExprKind::Unary: {
            const auto& unary = static_cast<const sql::UnaryExpr&>(expression);
            const std::string operand = format_expression(*unary.operand);
            switch (unary.op) {
                case sql::UnaryExpr::Op::Plus: return "+" + operand;
                case sql::UnaryExpr::Op::Minus: return "-" + operand;
                case sql::UnaryExpr::Op::Not: return "NOT " + operand;
            }
            break;
        }
        case sql::ExprKind::Binary: {
            const auto& binary = static_cast<const sql::BinaryExpr&>(expression);
            return "(" + format_expression(*binary.left) + " " +
                   std::string(binary_symbol(binary.op)) + " " +
                   format_expression(*binary.right) + ")";
        }
        case sql::ExprKind::IsNull: {
            const auto& check = static_cast<const sql::IsNullExpr&>(expression);
            return format_expression(*check.operand) + (check.negated ? " IS NOT NULL" : " IS NULL");
        }
        case sql::ExprKind::In: {
            const auto& in = static_cast<const sql::InExpr&>(expression);
            std::string result = format_expression(*in.operand) + (in.negated ? " NOT IN (" : " IN (");
            for (std::size_t i = 0; i < in.values.size(); ++i) {
                if (i > 0) {
                    result += ", ";
                }
                result += format_expression(*in.values[i]);
            }
            result += ')';
            return result;
        }
        case sql::ExprKind::Between: {
            const auto& between = static_cast<const sql::BetweenExpr&>(expression);
            return format_expression(*between.operand) + (between.negated ? " NOT BETWEEN " : " BETWEEN ") +
                   format_expression(*between.low) + " AND " + format_expression(*between.high);
        }
        case sql::ExprKind::FunctionCall: {
            const auto& call = static_cast<const sql::FunctionCallExpr&>(expression);
            std::string result = call.name + "(";
            if (call.star) {
                result += '*';
            } else {
                for (std::size_t i = 0; i < call.args.size(); ++i) {
                    if (i > 0) {
                        result += ", ";
                    }
                    result += format_expression(*call.args[i]);
                }
            }
            result += ')';
            return result;
        }
    }
    return "?";
}

}  // namespace minidb::exec
