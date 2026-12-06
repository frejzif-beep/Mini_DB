// MiniDB — реализация исполнителя DDL
//
//  CREATE TABLE: преобразование описаний колонок, вычисление константных
//  DEFAULT, приведение к типу колонки и добавление в каталог.
//  DROP TABLE: удаление из каталога. DESCRIBE: печать схемы как CREATE TABLE.

#include "minidb/exec/ddl_executor.hpp"

#include "minidb/exec/constant_evaluator.hpp"

#include <format>
#include <utility>
#include <vector>

namespace minidb::exec {
namespace {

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

        case sql::StatementKind::CreateIndex:
        case sql::StatementKind::DropIndex:
        case sql::StatementKind::Insert:
        case sql::StatementKind::Select:
        case sql::StatementKind::Update:
        case sql::StatementKind::Delete:
        case sql::StatementKind::Explain:
        case sql::StatementKind::Begin:
        case sql::StatementKind::Commit:
        case sql::StatementKind::Rollback:
        case sql::StatementKind::Checkpoint:
            break;
    }

    return Status::error(StatusCode::NotImplemented,
                         "DDL-исполнитель поддерживает CREATE TABLE, DROP TABLE и DESCRIBE");
}

}  // namespace minidb::exec
