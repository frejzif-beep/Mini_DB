// MiniDB — реализация вычисления константных выражений
//
//  Рекурсивно обходит литералы, унарные и бинарные операции. Числа
//  складываются как целые, если оба операнда целые, иначе как DOUBLE.
//  Деление на ноль и нечисловые операнды дают понятную ошибку.

#include "minidb/exec/constant_evaluator.hpp"

#include <format>

namespace minidb::exec {
namespace {

/// Ошибка «выражение не является константой».
Status not_constant() {
    return Status::error(StatusCode::TypeMismatch,
                         "значение должно быть константным выражением");
}

}  // namespace

/// Вычислить константное выражение.
Result<Value> evaluate_constant(const sql::Expr& expression) {
    switch (expression.kind()) {
        case sql::ExprKind::Literal:
            return static_cast<const sql::LiteralExpr&>(expression).value;

        case sql::ExprKind::Unary: {
            const auto& unary = static_cast<const sql::UnaryExpr&>(expression);
            auto operand = evaluate_constant(*unary.operand);
            if (!operand.ok()) {
                return operand.status();
            }
            if (operand.value().is_null()) {
                return Value::null();
            }

            switch (unary.op) {
                case sql::UnaryExpr::Op::Plus:
                    if (!is_numeric(operand.value().type())) {
                        return Status::error(StatusCode::TypeMismatch,
                                             "унарный плюс применим только к числам");
                    }
                    return operand.value();
                case sql::UnaryExpr::Op::Minus:
                    if (operand.value().type() == TypeId::Double) {
                        return Value::make_double(-operand.value().as_double());
                    }
                    if (is_integer(operand.value().type())) {
                        const std::int64_t number = operand.value().type() == TypeId::Int
                                                        ? operand.value().as_int()
                                                        : operand.value().as_bigint();
                        return Value::make_bigint(-number);
                    }
                    return Status::error(StatusCode::TypeMismatch,
                                         "унарный минус применим только к числам");
                case sql::UnaryExpr::Op::Not: {
                    auto boolean = operand.value().cast_to(TypeId::Bool);
                    if (!boolean.ok()) {
                        return boolean.status();
                    }
                    return Value::make_bool(!boolean.value().as_bool());
                }
            }
            break;
        }

        case sql::ExprKind::Binary: {
            const auto& binary = static_cast<const sql::BinaryExpr&>(expression);
            auto left = evaluate_constant(*binary.left);
            if (!left.ok()) {
                return left.status();
            }
            auto right = evaluate_constant(*binary.right);
            if (!right.ok()) {
                return right.status();
            }
            if (left.value().is_null() || right.value().is_null()) {
                return Value::null();
            }
            if (!is_numeric(left.value().type()) || !is_numeric(right.value().type())) {
                return Status::error(StatusCode::TypeMismatch,
                                     "константное выражение должно быть числовым");
            }

            const bool integer_math = is_integer(left.value().type()) &&
                                      is_integer(right.value().type());
            const std::int64_t left_integer =
                left.value().type() == TypeId::Int ? left.value().as_int()
                                                   : left.value().as_bigint();
            const std::int64_t right_integer =
                right.value().type() == TypeId::Int ? right.value().as_int()
                                                    : right.value().as_bigint();
            const double left_double = left.value().as_double();
            const double right_double = right.value().as_double();

            if (integer_math) {
                switch (binary.op) {
                    case sql::BinaryExpr::Op::Add:
                        return Value::make_bigint(left_integer + right_integer);
                    case sql::BinaryExpr::Op::Sub:
                        return Value::make_bigint(left_integer - right_integer);
                    case sql::BinaryExpr::Op::Mul:
                        return Value::make_bigint(left_integer * right_integer);
                    case sql::BinaryExpr::Op::Div:
                        if (right_integer == 0) {
                            return Status::error(StatusCode::ConstraintViolation,
                                                 "деление на ноль в константном выражении");
                        }
                        return Value::make_bigint(left_integer / right_integer);
                    case sql::BinaryExpr::Op::Mod:
                        if (right_integer == 0) {
                            return Status::error(StatusCode::ConstraintViolation,
                                                 "остаток от деления на ноль");
                        }
                        return Value::make_bigint(left_integer % right_integer);
                    default:
                        break;
                }
            }

            switch (binary.op) {
                case sql::BinaryExpr::Op::Add:
                    return Value::make_double(left_double + right_double);
                case sql::BinaryExpr::Op::Sub:
                    return Value::make_double(left_double - right_double);
                case sql::BinaryExpr::Op::Mul:
                    return Value::make_double(left_double * right_double);
                case sql::BinaryExpr::Op::Div:
                    if (right_double == 0.0) {
                        return Status::error(StatusCode::ConstraintViolation,
                                             "деление на ноль в константном выражении");
                    }
                    return Value::make_double(left_double / right_double);
                case sql::BinaryExpr::Op::Mod:
                    return Status::error(StatusCode::TypeMismatch,
                                         "остаток от деления доступен только для целых чисел");
                default:
                    return not_constant();
            }
        }

        case sql::ExprKind::ColumnRef:
        case sql::ExprKind::IsNull:
        case sql::ExprKind::In:
        case sql::ExprKind::Between:
        case sql::ExprKind::FunctionCall:
            return not_constant();
    }

    return not_constant();
}

}  // namespace minidb::exec
