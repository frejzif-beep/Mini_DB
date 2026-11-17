// ============================================================================
//  MiniDB — типы значений (TypeId)
//
//  Перечисление поддерживаемых типов (INT, BIGINT, DOUBLE, BOOL, VARCHAR)
//  и вспомогательные constexpr-функции: имя типа, размер в байтах,
//  проверки "целый / числовой / фиксированного размера".
// ============================================================================

#pragma once

#include <cstddef>
#include <cstdint>
#include <ostream>
#include <string_view>

namespace minidb {

/// Типы значений, поддерживаемые MiniDB.
///
/// `Invalid` — отсутствие типа (NULL или ещё не выведенный тип).
/// Порядок значений не является частью формата файла БД.
enum class TypeId : std::uint8_t {
    Invalid = 0,
    Int,      ///< 32-битное целое со знаком
    BigInt,   ///< 64-битное целое со знаком
    Double,   ///< 64-битное число с плавающей точкой
    Bool,     ///< логическое значение
    Varchar,  ///< строка переменной длины
};

/// Имя типа в SQL-нотации.
[[nodiscard]] constexpr std::string_view type_name(TypeId type) noexcept {
    switch (type) {
        case TypeId::Invalid: return "INVALID";
        case TypeId::Int: return "INT";
        case TypeId::BigInt: return "BIGINT";
        case TypeId::Double: return "DOUBLE";
        case TypeId::Bool: return "BOOL";
        case TypeId::Varchar: return "VARCHAR";
    }
    return "INVALID";
}

inline std::ostream& operator<<(std::ostream& os, TypeId type) {
    return os << type_name(type);
}

/// Тип является допустимым (не Invalid).
[[nodiscard]] constexpr bool is_valid(TypeId type) noexcept {
    return type != TypeId::Invalid;
}

/// Целочисленный тип (Int или BigInt).
[[nodiscard]] constexpr bool is_integer(TypeId type) noexcept {
    return type == TypeId::Int || type == TypeId::BigInt;
}

/// Числовой тип (целый или Double).
[[nodiscard]] constexpr bool is_numeric(TypeId type) noexcept {
    return is_integer(type) || type == TypeId::Double;
}

/// Тип имеет фиксированный размер в байтах.
[[nodiscard]] constexpr bool is_fixed_size(TypeId type) noexcept {
    return is_valid(type) && type != TypeId::Varchar;
}

/// Размер фиксированной части значения в байтах (0 для VARCHAR и Invalid).
[[nodiscard]] constexpr std::size_t fixed_size(TypeId type) noexcept {
    switch (type) {
        case TypeId::Int: return 4;
        case TypeId::BigInt: return 8;
        case TypeId::Double: return 8;
        case TypeId::Bool: return 1;
        case TypeId::Invalid:
        case TypeId::Varchar: return 0;
    }
    return 0;
}

}  // namespace minidb
