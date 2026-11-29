// MiniDB — каталог таблиц (в памяти)
//
//  Хранит таблицы по имени, ищет их без учёта регистра, проверяет
//  дубликаты и валидирует схему при создании. На этапе 2 каталог живёт
//  только в памяти; сохранение в системные страницы будет на этапе 3.

#pragma once

#include "minidb/catalog/schema.hpp"
#include "minidb/common/result.hpp"

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace minidb {

/// Таблица в каталоге: имя и схема.
struct TableInfo {
    std::string name;
    Schema schema;
};

/// Каталог таблиц.
class Catalog {
public:
    /// Создать таблицу; проверяет дубликат имени и корректность схемы.
    [[nodiscard]] Status create_table(std::string name, Schema schema);

    /// Удалить таблицу по имени.
    [[nodiscard]] Status drop_table(std::string_view name);

    /// Найти таблицу; ошибка TableNotFound, если её нет.
    [[nodiscard]] Result<const TableInfo*> find_table(std::string_view name) const;

    /// Есть ли таблица с таким именем (без учёта регистра).
    [[nodiscard]] bool table_exists(std::string_view name) const;

    /// Имена таблиц, отсортированные без учёта регистра.
    [[nodiscard]] std::vector<std::string> table_names() const;

    /// Количество таблиц.
    [[nodiscard]] std::size_t table_count() const noexcept { return tables_.size(); }

    /// Все таблицы в порядке создания.
    [[nodiscard]] const std::vector<TableInfo>& tables() const noexcept { return tables_; }

private:
    /// Индекс таблицы по имени без учёта регистра.
    [[nodiscard]] std::optional<std::size_t> find_index(std::string_view name) const;

    std::vector<TableInfo> tables_;
};

}  // namespace minidb
