// MiniDB — каталог таблиц
//
//  Хранит таблицы по имени, ищет их без учёта регистра, проверяет
//  дубликаты и валидирует схему при создании. Умеет сериализоваться
//  в системные страницы файла БД и загружаться обратно при открытии.

#pragma once

#include "minidb/catalog/schema.hpp"
#include "minidb/common/constants.hpp"
#include "minidb/common/result.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace minidb {

/// Таблица в каталоге: имя и схема.
struct TableInfo {
    std::string name;
    Schema schema;
    std::uint32_t first_page_id = kInvalidPageId;  ///< первая страница TableHeap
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

    /// Запомнить первую страницу таблицы (нужно для персистентности).
    [[nodiscard]] Status set_first_page_id(std::string_view name, std::uint32_t page_id);

    /// Сериализовать каталог в байты для системных страниц.
    [[nodiscard]] std::vector<std::uint8_t> serialize() const;

    /// Загрузить каталог из байтов; при повреждении — FileCorrupted.
    [[nodiscard]] Status deserialize(std::span<const std::uint8_t> data);

private:
    /// Индекс таблицы по имени без учёта регистра.
    [[nodiscard]] std::optional<std::size_t> find_index(std::string_view name) const;

    std::vector<TableInfo> tables_;
};

}  // namespace minidb
