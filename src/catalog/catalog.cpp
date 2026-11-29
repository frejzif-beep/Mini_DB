// MiniDB — реализация каталога таблиц
//
//  Создание, поиск и удаление таблиц; имена сравниваются без учёта регистра,
//  при создании проверяются дубликаты и схема. Каталог пока в памяти.

#include "minidb/catalog/catalog.hpp"

#include "minidb/common/string_utils.hpp"

#include <algorithm>
#include <format>
#include <utility>

namespace minidb {

/// Создать таблицу.
Status Catalog::create_table(std::string name, Schema schema) {
    const std::string trimmed = trim_copy(name);
    if (trimmed.empty()) {
        return Status::error(StatusCode::InvalidArgument,
                             "имя таблицы не может быть пустым");
    }

    if (find_index(trimmed).has_value()) {
        return Status::error(StatusCode::TableAlreadyExists,
                             std::format("таблица \"{}\" уже существует", trimmed));
    }

    Status validation = schema.validate();
    if (!validation.ok()) {
        return validation;
    }

    tables_.push_back(TableInfo{trimmed, std::move(schema)});
    return Status::success();
}

/// Удалить таблицу по имени.
Status Catalog::drop_table(std::string_view name) {
    const auto index = find_index(name);
    if (!index.has_value()) {
        return Status::error(StatusCode::TableNotFound,
                             std::format("таблица \"{}\" не найдена", name));
    }
    tables_.erase(tables_.begin() + static_cast<std::ptrdiff_t>(*index));
    return Status::success();
}

/// Найти таблицу.
Result<const TableInfo*> Catalog::find_table(std::string_view name) const {
    const auto index = find_index(name);
    if (!index.has_value()) {
        return Status::error(StatusCode::TableNotFound,
                             std::format("таблица \"{}\" не найдена", name));
    }
    return &tables_[*index];
}

/// Есть ли таблица с таким именем.
bool Catalog::table_exists(std::string_view name) const {
    return find_index(name).has_value();
}

/// Имена таблиц, отсортированные без учёта регистра.
std::vector<std::string> Catalog::table_names() const {
    std::vector<std::string> names;
    names.reserve(tables_.size());
    for (const TableInfo& table : tables_) {
        names.push_back(table.name);
    }

    std::sort(names.begin(), names.end(), [](const std::string& lhs, const std::string& rhs) {
        const std::string left = to_lower_ascii(lhs);
        const std::string right = to_lower_ascii(rhs);
        if (left != right) {
            return left < right;
        }
        return lhs < rhs;
    });
    return names;
}

/// Индекс таблицы по имени без учёта регистра.
std::optional<std::size_t> Catalog::find_index(std::string_view name) const {
    for (std::size_t i = 0; i < tables_.size(); ++i) {
        if (iequals(tables_[i].name, name)) {
            return i;
        }
    }
    return std::nullopt;
}

}  // namespace minidb
