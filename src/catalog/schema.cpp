// MiniDB — реализация схемы таблицы
//
//  Проверки DDL (дубликаты, типы, один PRIMARY KEY, DEFAULT), поиск колонок
//  без учёта регистра и печать схемы в виде CREATE TABLE для DESCRIBE.

#include "minidb/catalog/schema.hpp"

#include "minidb/common/string_utils.hpp"

#include <algorithm>
#include <cassert>
#include <format>
#include <string>
#include <vector>

namespace minidb {
namespace {

/// Дополнить строку пробелами справа до нужной ширины.
std::string pad_right(std::string_view text, std::size_t width) {
    std::string result{text};
    if (result.size() < width) {
        result.append(width - result.size(), ' ');
    }
    return result;
}

/// Собрать ограничения колонки для CREATE TABLE.
std::string column_constraints(const Column& column) {
    std::vector<std::string> parts;
    if (column.primary_key) {
        parts.push_back("PRIMARY KEY");
    } else if (column.not_null) {
        parts.push_back("NOT NULL");
    }
    if (column.unique) {
        parts.push_back("UNIQUE");
    }
    if (column.has_default) {
        parts.push_back("DEFAULT " + column.default_value.to_sql_literal());
    }

    std::string result;
    for (const std::string& part : parts) {
        if (!result.empty()) {
            result += ' ';
        }
        result += part;
    }
    return result;
}

}  // namespace

/// Создать схему из готового списка колонок.
Schema::Schema(std::vector<Column> columns) : columns_(std::move(columns)) {}

/// Колонка по индексу.
const Column& Schema::at(std::size_t index) const {
    assert(index < columns_.size() && "Schema::at: индекс вне диапазона");
    return columns_[index];
}

/// Найти колонку по имени без учёта регистра.
const Column* Schema::find(std::string_view name) const {
    for (const Column& column : columns_) {
        if (iequals(column.name, name)) {
            return &column;
        }
    }
    return nullptr;
}

/// Индекс колонки по имени без учёта регистра.
std::optional<std::size_t> Schema::index_of(std::string_view name) const {
    for (std::size_t i = 0; i < columns_.size(); ++i) {
        if (iequals(columns_[i].name, name)) {
            return i;
        }
    }
    return std::nullopt;
}

/// Колонка PRIMARY KEY или nullptr.
const Column* Schema::primary_key() const {
    for (const Column& column : columns_) {
        if (column.primary_key) {
            return &column;
        }
    }
    return nullptr;
}

/// Проверить корректность схемы.
Status Schema::validate() const {
    if (columns_.empty()) {
        return Status::error(StatusCode::ConstraintViolation,
                             "таблица должна содержать хотя бы одну колонку");
    }

    std::vector<std::string> names;
    bool has_primary_key = false;

    for (const Column& column : columns_) {
        if (column.name.empty()) {
            return Status::error(StatusCode::InvalidArgument,
                                 "имя колонки не может быть пустым");
        }

        for (const std::string& existing : names) {
            if (iequals(existing, column.name)) {
                return Status::error(StatusCode::DuplicateColumn,
                                     std::format("колонка \"{}\" уже существует", column.name));
            }
        }
        names.push_back(column.name);

        if (!is_valid(column.type)) {
            return Status::error(
                StatusCode::TypeMismatch,
                std::format("колонка \"{}\" имеет недопустимый тип", column.name));
        }

        if (column.type == TypeId::Varchar &&
            (column.varchar_length == 0 || column.varchar_length > 65535)) {
            return Status::error(
                StatusCode::ConstraintViolation,
                std::format("для колонки \"{}\" нужно указать VARCHAR(n), n = 1..65535",
                            column.name));
        }

        if (column.primary_key) {
            if (has_primary_key) {
                return Status::error(StatusCode::ConstraintViolation,
                                     "PRIMARY KEY можно указать только для одной колонки");
            }
            has_primary_key = true;
            if (!column.not_null) {
                return Status::error(
                    StatusCode::ConstraintViolation,
                    std::format("PRIMARY KEY колонки \"{}\" подразумевает NOT NULL",
                                column.name));
            }
        }

        if (column.has_default) {
            if (column.default_value.is_null()) {
                if (column.not_null) {
                    return Status::error(
                        StatusCode::ConstraintViolation,
                        std::format("колонка \"{}\" NOT NULL не может иметь DEFAULT NULL",
                                    column.name));
                }
                continue;
            }

            auto cast = column.default_value.cast_to(column.type);
            if (!cast.ok()) {
                return Status::error(
                    StatusCode::TypeMismatch,
                    std::format("значение по умолчанию для колонки \"{}\" несовместимо с {}: {}",
                                column.name, column.type_sql(), cast.status().message()));
            }

            if (column.type == TypeId::Varchar &&
                utf8_length(cast.value().as_varchar()) > column.varchar_length) {
                return Status::error(
                    StatusCode::ConstraintViolation,
                    std::format("значение по умолчанию для колонки \"{}\" длиннее VARCHAR({})",
                                column.name, column.varchar_length));
            }
        }
    }

    return Status::success();
}

/// Напечатать схему в виде CREATE TABLE.
std::string Schema::to_sql(std::string_view table_name) const {
    if (columns_.empty()) {
        return std::format("CREATE TABLE {} ();\n", table_name);
    }

    std::size_t name_width = 0;
    std::size_t type_width = 0;
    for (const Column& column : columns_) {
        name_width = std::max(name_width, column.name.size());
        type_width = std::max(type_width, column.type_sql().size());
    }

    std::string result = std::format("CREATE TABLE {} (\n", table_name);
    for (std::size_t i = 0; i < columns_.size(); ++i) {
        const Column& column = columns_[i];
        result += "    ";
        result += pad_right(column.name, name_width);
        result += "  ";
        result += pad_right(column.type_sql(), type_width);

        const std::string constraints = column_constraints(column);
        if (!constraints.empty()) {
            result += "  ";
            result += constraints;
        }

        if (i + 1 < columns_.size()) {
            result += ',';
        }
        result += '\n';
    }
    result += ");\n";
    return result;
}

}  // namespace minidb
