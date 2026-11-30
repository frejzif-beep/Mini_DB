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
#include <utility>
#include <vector>

namespace minidb {

/// Индекс таблицы: имя, колонка и корень B+Tree.
struct IndexInfo {
    std::string name;
    std::string column;
    std::uint32_t root_page_id = kInvalidPageId;  ///< корневая страница B+Tree
    bool unique = false;                          ///< запрещает повторяющиеся ключи
};

/// Таблица в каталоге: имя, схема и индексы.
struct TableInfo {
    std::string name;
    Schema schema;
    std::uint32_t first_page_id = kInvalidPageId;  ///< первая страница TableHeap
    std::vector<IndexInfo> indexes;                ///< индексы таблицы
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

    /// Добавить индекс таблицы; имя индекса должно быть уникальным в каталоге.
    [[nodiscard]] Status create_index(std::string_view table, IndexInfo index);

    /// Удалить индекс таблицы по имени.
    [[nodiscard]] Status drop_index(std::string_view table, std::string_view index_name);

    /// Обновить корневую страницу индекса (после split корня).
    [[nodiscard]] Status set_index_root(std::string_view table, std::string_view index_name,
                                        std::uint32_t root_page_id);

    /// Найти индекс по колонке таблицы; nullptr, если такого нет.
    [[nodiscard]] const IndexInfo* find_index(std::string_view table,
                                              std::string_view column) const;

    /// Найти индекс по имени во всём каталоге; возвращает имя таблицы и индекс.
    [[nodiscard]] Result<std::pair<std::string, const IndexInfo*>> find_index_by_name(
        std::string_view index_name) const;

    /// Есть ли индекс с таким именем во всём каталоге.
    [[nodiscard]] bool index_name_exists(std::string_view index_name) const;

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
