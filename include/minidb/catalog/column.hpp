// MiniDB — описание колонки таблицы
//
//  Имя, тип, длина VARCHAR, ограничения (NOT NULL, PRIMARY KEY, UNIQUE)
//  и значение по умолчанию. Используется схемой и каталогом; о страницах
//  и файлах ничего не знает.

#pragma once

#include "minidb/common/type_id.hpp"
#include "minidb/common/value.hpp"

#include <cstddef>
#include <format>
#include <string>

namespace minidb {

/// Описание одной колонки таблицы.
struct Column {
    std::string name;
    TypeId type = TypeId::Invalid;
    std::size_t varchar_length = 0;  ///< длина для VARCHAR(n)
    bool not_null = false;
    bool primary_key = false;
    bool unique = false;
    bool has_default = false;
    Value default_value;

    /// Может ли колонка содержать NULL.
    [[nodiscard]] bool accepts_null() const noexcept { return !not_null; }

    /// SQL-имя типа: "INT", "VARCHAR(50)".
    [[nodiscard]] std::string type_sql() const {
        if (type == TypeId::Varchar) {
            return std::format("VARCHAR({})", varchar_length);
        }
        return std::string{type_name(type)};
    }
};

}  // namespace minidb
