// MiniDB — схема таблицы
//
//  Набор колонок с проверками DDL: уникальность имён без учёта регистра,
//  допустимость типов, одна колонка PRIMARY KEY, корректность DEFAULT.
//  Умеет печатать себя в виде CREATE TABLE для DESCRIBE и .schema.

#pragma once

#include "minidb/catalog/column.hpp"
#include "minidb/common/status.hpp"

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace minidb {

/// Схема таблицы: упорядоченный список колонок.
class Schema {
public:
    /// Пустая схема.
    Schema() = default;

    /// Создать схему из готового списка колонок.
    explicit Schema(std::vector<Column> columns);

    /// Все колонки по порядку.
    [[nodiscard]] const std::vector<Column>& columns() const noexcept { return columns_; }

    /// Количество колонок.
    [[nodiscard]] std::size_t size() const noexcept { return columns_.size(); }

    /// Есть ли колонки.
    [[nodiscard]] bool empty() const noexcept { return columns_.empty(); }

    /// Колонка по индексу (индекс должен быть в диапазоне).
    [[nodiscard]] const Column& at(std::size_t index) const;

    /// Найти колонку по имени без учёта регистра; nullptr, если нет.
    [[nodiscard]] const Column* find(std::string_view name) const;

    /// Индекс колонки по имени без учёта регистра.
    [[nodiscard]] std::optional<std::size_t> index_of(std::string_view name) const;

    /// Колонка PRIMARY KEY или nullptr.
    [[nodiscard]] const Column* primary_key() const;

    /// Проверить корректность схемы; при ошибке вернуть Status.
    [[nodiscard]] Status validate() const;

    /// Напечатать схему как CREATE TABLE.
    [[nodiscard]] std::string to_sql(std::string_view table_name) const;

private:
    std::vector<Column> columns_;
};

}  // namespace minidb
