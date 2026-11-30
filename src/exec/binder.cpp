// MiniDB — реализация Binder
//
//  Рекурсивно обходит выражение. Для колонок ищет индекс в схеме с учётом
//  алиаса таблицы, для арифметики проверяет числовые типы, для функций —
//  имя и число аргументов. Тип выражения выводится для проверок и EXPLAIN.

#include "minidb/exec/binder.hpp"

#include "minidb/common/string_utils.hpp"

#include <format>

namespace minidb::exec {
namespace {

/// Тип результата арифметики.
TypeId arithmetic_type(TypeId left, TypeId right) {
    if (left == TypeId::Invalid || right == TypeId::Invalid) {
        return TypeId::Invalid;
    }
    if (left == TypeId::Double || right == TypeId::Double) {
        return TypeId::Double;
    }
    return TypeId::BigInt;
}

}  // namespace

/// Вывести тип выражения.
Result<TypeId> Binder::infer_type(const sql::Expr& expression, const RowContext& context) {
    switch (expression.kind()) {
        case sql::ExprKind::Literal:
            return static_cast<const sql::LiteralExpr&>(expression).value.type();

        case sql::ExprKind::ColumnRef: {
            const auto& reference = static_cast<const sql::ColumnRefExpr&>(expression);
            auto resolved = resolve_column(reference, context);
            if (!resolved.ok()) {
                return resolved.status();
            }
            return resolved.value().column->type;
        }

        case sql::ExprKind::Unary: {
            const auto& unary = static_cast<const sql::UnaryExpr&>(expression);
            auto operand = infer_type(*unary.operand, context);
            if (!operand.ok()) {
                return operand.status();
            }
            if (unary.op == sql::UnaryExpr::Op::Not) {
                return TypeId::Bool;
            }
            if (operand.value() != TypeId::Invalid && !is_numeric(operand.value())) {
                return Status::error(StatusCode::TypeMismatch,
                                     "унарный плюс/минус применим только к числам");
            }
            return operand.value();
        }

        case sql::ExprKind::Binary: {
            const auto& binary = static_cast<const sql::BinaryExpr&>(expression);
            auto left = infer_type(*binary.left, context);
            if (!left.ok()) {
                return left.status();
            }
            auto right = infer_type(*binary.right, context);
            if (!right.ok()) {
                return right.status();
            }

            switch (binary.op) {
                case sql::BinaryExpr::Op::Add:
                case sql::BinaryExpr::Op::Sub:
                case sql::BinaryExpr::Op::Mul:
                case sql::BinaryExpr::Op::Div:
                case sql::BinaryExpr::Op::Mod:
                    if ((left.value() != TypeId::Invalid && !is_numeric(left.value())) ||
                        (right.value() != TypeId::Invalid && !is_numeric(right.value()))) {
                        return Status::error(StatusCode::TypeMismatch,
                                             "арифметическая операция применима только к числам");
                    }
                    return arithmetic_type(left.value(), right.value());
                case sql::BinaryExpr::Op::Eq:
                case sql::BinaryExpr::Op::NotEq:
                case sql::BinaryExpr::Op::Lt:
                case sql::BinaryExpr::Op::LtEq:
                case sql::BinaryExpr::Op::Gt:
                case sql::BinaryExpr::Op::GtEq:
                case sql::BinaryExpr::Op::And:
                case sql::BinaryExpr::Op::Or:
                case sql::BinaryExpr::Op::Like:
                case sql::BinaryExpr::Op::NotLike:
                    return TypeId::Bool;
            }
            break;
        }

        case sql::ExprKind::IsNull:
            return TypeId::Bool;

        case sql::ExprKind::In: {
            const auto& in = static_cast<const sql::InExpr&>(expression);
            auto operand = infer_type(*in.operand, context);
            if (!operand.ok()) {
                return operand.status();
            }
            for (const sql::ExprPtr& value : in.values) {
                auto type = infer_type(*value, context);
                if (!type.ok()) {
                    return type.status();
                }
            }
            return TypeId::Bool;
        }

        case sql::ExprKind::Between: {
            const auto& between = static_cast<const sql::BetweenExpr&>(expression);
            auto operand = infer_type(*between.operand, context);
            if (!operand.ok()) {
                return operand.status();
            }
            auto low = infer_type(*between.low, context);
            if (!low.ok()) {
                return low.status();
            }
            auto high = infer_type(*between.high, context);
            if (!high.ok()) {
                return high.status();
            }
            return TypeId::Bool;
        }

        case sql::ExprKind::FunctionCall: {
            const auto& call = static_cast<const sql::FunctionCallExpr&>(expression);
            for (const sql::ExprPtr& argument : call.args) {
                auto type = infer_type(*argument, context);
                if (!type.ok()) {
                    return type.status();
                }
            }

            if (iequals(call.name, "COUNT")) {
                if (!call.star && call.args.size() != 1) {
                    return Status::error(StatusCode::InvalidArgument,
                                         "COUNT ожидает * или один аргумент");
                }
                return TypeId::BigInt;
            }
            if (iequals(call.name, "SUM") || iequals(call.name, "AVG") ||
                iequals(call.name, "MIN") || iequals(call.name, "MAX")) {
                if (call.star || call.args.size() != 1) {
                    return Status::error(StatusCode::InvalidArgument,
                                         std::format("{} ожидает один аргумент", call.name));
                }
                auto argument = infer_type(*call.args[0], context);
                if (!argument.ok()) {
                    return argument.status();
                }
                if (iequals(call.name, "MIN") || iequals(call.name, "MAX")) {
                    return argument.value();
                }
                if (argument.value() != TypeId::Invalid && !is_numeric(argument.value())) {
                    return Status::error(StatusCode::TypeMismatch,
                                         std::format("{} применим только к числам", call.name));
                }
                if (iequals(call.name, "AVG") || argument.value() == TypeId::Double) {
                    return TypeId::Double;
                }
                return TypeId::BigInt;
            }
            if (iequals(call.name, "LOWER") || iequals(call.name, "UPPER")) {
                if (call.star || call.args.size() != 1) {
                    return Status::error(StatusCode::InvalidArgument,
                                         std::format("{} ожидает один аргумент", call.name));
                }
                return TypeId::Varchar;
            }
            if (iequals(call.name, "LENGTH")) {
                if (call.star || call.args.size() != 1) {
                    return Status::error(StatusCode::InvalidArgument,
                                         "LENGTH ожидает один аргумент");
                }
                return TypeId::Int;
            }
            if (iequals(call.name, "ABS")) {
                if (call.star || call.args.size() != 1) {
                    return Status::error(StatusCode::InvalidArgument,
                                         "ABS ожидает один аргумент");
                }
                auto argument = infer_type(*call.args[0], context);
                if (!argument.ok()) {
                    return argument.status();
                }
                if (argument.value() != TypeId::Invalid && !is_numeric(argument.value())) {
                    return Status::error(StatusCode::TypeMismatch,
                                         "ABS применим только к числам");
                }
                return argument.value();
            }
            return Status::error(StatusCode::NotImplemented,
                                 std::format("функция {} пока не поддерживается", call.name));
        }
    }

    return Status::error(StatusCode::Internal, "неизвестный вид выражения");
}

/// Проверить выражение.
Status Binder::bind_expression(const sql::Expr& expression, const RowContext& context) {
    auto type = infer_type(expression, context);
    if (!type.ok()) {
        return type.status();
    }
    return Status::success();
}

/// Проверить WHERE.
Status Binder::bind_where(const sql::Expr* expression, const RowContext& context) {
    if (expression == nullptr) {
        return Status::success();
    }
    return bind_expression(*expression, context);
}

}  // namespace minidb::exec
