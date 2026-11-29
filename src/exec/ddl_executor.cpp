// MiniDB — реализация исполнителя DDL
//
//  CREATE TABLE: преобразование описаний колонок, вычисление константных
//  DEFAULT, приведение к типу колонки и добавление в каталог.
//  DROP TABLE: удаление из каталога. DESCRIBE: печать схемы как CREATE TABLE.

#include "minidb/exec/ddl_executor.hpp"

#include <format>
#include <utility>
#include <vector>

namespace minidb::exec {
namespace {

/// Вычислить константное выражение (литерал, унарный минус, арифметика).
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
                                     "значение по умолчанию должно быть числовым выражением");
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
                                                 "деление на ноль в DEFAULT");
                        }
                        return Value::make_bigint(left_integer / right_integer);
                    case sql::BinaryExpr::Op::Mod:
                        if (right_integer == 0) {
                            return Status::error(StatusCode::ConstraintViolation,
                                                 "остаток от деления на ноль в DEFAULT");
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
                                             "деление на ноль в DEFAULT");
                    }
                    return Value::make_double(left_double / right_double);
                case sql::BinaryExpr::Op::Mod:
                    return Status::error(StatusCode::TypeMismatch,
                                         "остаток от деления доступен только для целых чисел");
                default:
                    break;
            }
            return Status::error(StatusCode::TypeMismatch,
                                 "значение по умолчанию должно быть константным выражением");
        }

        case sql::ExprKind::ColumnRef:
        case sql::ExprKind::IsNull:
        case sql::ExprKind::FunctionCall:
            return Status::error(StatusCode::TypeMismatch,
                                 "значение по умолчанию должно быть константой");
    }

    return Status::error(StatusCode::TypeMismatch,
                         "значение по умолчанию должно быть константой");
}

/// Преобразовать описание колонки из AST в колонку каталога.
Result<Column> convert_column(const sql::ColumnDef& definition) {
    Column column;
    column.name = definition.name;
    column.type = definition.type;
    column.varchar_length = definition.varchar_length;
    column.not_null = definition.not_null || definition.primary_key;
    column.primary_key = definition.primary_key;
    column.unique = definition.unique;

    if (definition.has_default) {
        if (definition.default_value == nullptr) {
            return Status::error(StatusCode::Internal,
                                 "DEFAULT без выражения: ошибка парсера");
        }
        auto value = evaluate_constant(*definition.default_value);
        if (!value.ok()) {
            return value.status();
        }
        auto cast = value.value().cast_to(column.type);
        if (!cast.ok()) {
            return Status::error(
                StatusCode::TypeMismatch,
                std::format("значение по умолчанию для колонки \"{}\" несовместимо с {}: {}",
                            column.name, column.type_sql(), cast.status().message()));
        }
        column.has_default = true;
        column.default_value = std::move(cast).value();
    }

    return column;
}

}  // namespace

/// Выполнить DDL-инструкцию над каталогом.
Result<DdlResult> execute_ddl(Catalog& catalog, const sql::Statement& statement) {
    switch (statement.kind()) {
        case sql::StatementKind::CreateTable: {
            const auto& create = static_cast<const sql::CreateTableStmt&>(statement);
            std::vector<Column> columns;
            columns.reserve(create.columns.size());
            for (const sql::ColumnDef& definition : create.columns) {
                auto column = convert_column(definition);
                if (!column.ok()) {
                    return column.status();
                }
                columns.push_back(std::move(column).value());
            }

            Status created = catalog.create_table(create.table, Schema(std::move(columns)));
            if (!created.ok()) {
                return created;
            }
            return DdlResult{std::format(
                                 "CREATE TABLE {}  ·  колонок {}  ·  таблица добавлена в каталог",
                                 create.table, create.columns.size()),
                             ""};
        }

        case sql::StatementKind::DropTable: {
            const auto& drop = static_cast<const sql::DropTableStmt&>(statement);
            auto table = catalog.find_table(drop.table);
            if (!table.ok()) {
                return table.status();
            }
            const std::size_t columns = table.value()->schema.size();
            Status dropped = catalog.drop_table(drop.table);
            if (!dropped.ok()) {
                return dropped;
            }
            return DdlResult{std::format(
                                 "DROP TABLE {}  ·  колонок {}  ·  таблица удалена из каталога",
                                 drop.table, columns),
                             ""};
        }

        case sql::StatementKind::DescribeTable: {
            const auto& describe = static_cast<const sql::DescribeStmt&>(statement);
            auto table = catalog.find_table(describe.table);
            if (!table.ok()) {
                return table.status();
            }
            const TableInfo& info = *table.value();
            return DdlResult{std::format("DESCRIBE {}  ·  колонок {}", info.name,
                                         info.schema.size()),
                             info.schema.to_sql(info.name)};
        }

        case sql::StatementKind::Insert:
        case sql::StatementKind::Select:
            break;
    }

    return Status::error(StatusCode::NotImplemented,
                         "DDL-исполнитель поддерживает CREATE TABLE, DROP TABLE и DESCRIBE");
}

}  // namespace minidb::exec
