// ============================================================================
//  MiniDB — реализация Value
//
//  Создание значений разных типов, доступ к ним, числовое сравнение
//  (INT/BIGINT точно, с участием DOUBLE — через приведение), SQL-семантика
//  NULL, полный порядок для сортировки и форматирование в текст.
// ============================================================================

#include "minidb/common/value.hpp"

#include <cassert>
#include <charconv>
#include <type_traits>
#include <utility>

namespace minidb {
namespace {

bool is_integral_storage(const Value::Storage& storage) noexcept {
    return std::holds_alternative<std::int32_t>(storage) ||
           std::holds_alternative<std::int64_t>(storage);
}

std::int64_t to_int64(const Value::Storage& storage) {
    if (const auto* value = std::get_if<std::int32_t>(&storage)) {
        return *value;
    }
    if (const auto* value = std::get_if<std::int64_t>(&storage)) {
        return *value;
    }
    assert(false && "to_int64: значение не является целым числом");
    return 0;
}

double to_double(const Value::Storage& storage) {
    if (const auto* value = std::get_if<std::int32_t>(&storage)) {
        return static_cast<double>(*value);
    }
    if (const auto* value = std::get_if<std::int64_t>(&storage)) {
        return static_cast<double>(*value);
    }
    if (const auto* value = std::get_if<double>(&storage)) {
        return *value;
    }
    assert(false && "to_double: значение не является числом");
    return 0.0;
}

int sign(int value) noexcept {
    return (value > 0) - (value < 0);
}

int compare_numbers(const Value::Storage& lhs, const Value::Storage& rhs) {
    if (is_integral_storage(lhs) && is_integral_storage(rhs)) {
        const std::int64_t left = to_int64(lhs);
        const std::int64_t right = to_int64(rhs);
        return (left < right) ? -1 : (left > right ? 1 : 0);
    }

    // std::strong_order корректно обрабатывает NaN.
    const auto ordering = std::strong_order(to_double(lhs), to_double(rhs));
    if (ordering < 0) {
        return -1;
    }
    if (ordering > 0) {
        return 1;
    }
    return 0;
}

int type_rank(TypeId type) noexcept {
    switch (type) {
        case TypeId::Invalid: return 0;
        case TypeId::Int:
        case TypeId::BigInt:
        case TypeId::Double: return 1;
        case TypeId::Bool: return 2;
        case TypeId::Varchar: return 3;
    }
    return 0;
}

std::string format_double(double value) {
    char buffer[64];
    const auto result = std::to_chars(buffer, buffer + sizeof(buffer), value);
    return std::string(buffer, result.ptr);
}

}  // namespace

Value Value::make_int(std::int32_t value) {
    return Value{Storage{value}};
}

Value Value::make_bigint(std::int64_t value) {
    return Value{Storage{value}};
}

Value Value::make_double(double value) {
    return Value{Storage{value}};
}

Value Value::make_bool(bool value) {
    return Value{Storage{value}};
}

Value Value::make_varchar(std::string value) {
    return Value{Storage{std::move(value)}};
}

Value Value::make_varchar(std::string_view value) {
    return Value{Storage{std::string(value)}};
}

Value Value::make_varchar(const char* value) {
    return Value{Storage{std::string(value)}};
}

bool Value::is_null() const noexcept {
    return std::holds_alternative<std::monostate>(data_);
}

TypeId Value::type() const noexcept {
    switch (data_.index()) {
        case 0: return TypeId::Invalid;
        case 1: return TypeId::Int;
        case 2: return TypeId::BigInt;
        case 3: return TypeId::Double;
        case 4: return TypeId::Bool;
        case 5: return TypeId::Varchar;
        default: return TypeId::Invalid;
    }
}

std::int32_t Value::as_int() const {
    return std::get<std::int32_t>(data_);
}

std::int64_t Value::as_bigint() const {
    return std::get<std::int64_t>(data_);
}

double Value::as_double() const {
    return std::visit(
        [](const auto& stored) -> double {
            using Stored = std::decay_t<decltype(stored)>;
            if constexpr (std::is_same_v<Stored, std::int32_t> ||
                          std::is_same_v<Stored, std::int64_t>) {
                return static_cast<double>(stored);
            } else if constexpr (std::is_same_v<Stored, double>) {
                return stored;
            } else if constexpr (std::is_same_v<Stored, bool>) {
                return stored ? 1.0 : 0.0;
            } else {
                assert(false && "as_double: значение не является числом");
                return 0.0;
            }
        },
        data_);
}

bool Value::as_bool() const {
    return std::get<bool>(data_);
}

const std::string& Value::as_varchar() const {
    return std::get<std::string>(data_);
}

std::optional<int> Value::compare(const Value& other) const noexcept {
    if (is_null() || other.is_null()) {
        return std::nullopt;
    }

    const TypeId lhs_type = type();
    const TypeId rhs_type = other.type();

    if (is_numeric(lhs_type) && is_numeric(rhs_type)) {
        return compare_numbers(data_, other.data_);
    }
    if (lhs_type == TypeId::Bool && rhs_type == TypeId::Bool) {
        const bool left = as_bool();
        const bool right = other.as_bool();
        return (left == right) ? 0 : (left ? 1 : -1);
    }
    if (lhs_type == TypeId::Varchar && rhs_type == TypeId::Varchar) {
        return sign(as_varchar().compare(other.as_varchar()));
    }
    return std::nullopt;
}

std::strong_ordering Value::total_order(const Value& other) const noexcept {
    const int lhs_rank = type_rank(type());
    const int rhs_rank = type_rank(other.type());

    if (lhs_rank != rhs_rank) {
        return lhs_rank < rhs_rank ? std::strong_ordering::less : std::strong_ordering::greater;
    }

    switch (lhs_rank) {
        case 0:
            return std::strong_ordering::equal;
        case 1: {
            const int ordering = compare_numbers(data_, other.data_);
            if (ordering < 0) {
                return std::strong_ordering::less;
            }
            return ordering > 0 ? std::strong_ordering::greater : std::strong_ordering::equal;
        }
        case 2: {
            const bool left = as_bool();
            const bool right = other.as_bool();
            if (left == right) {
                return std::strong_ordering::equal;
            }
            return left ? std::strong_ordering::greater : std::strong_ordering::less;
        }
        case 3:
            return as_varchar() <=> other.as_varchar();
        default:
            return std::strong_ordering::equal;
    }
}

bool Value::equals(const Value& other) const noexcept {
    const auto ordering = compare(other);
    return ordering.has_value() && *ordering == 0;
}

std::string Value::to_string() const {
    if (is_null()) {
        return "NULL";
    }

    switch (data_.index()) {
        case 1: return std::to_string(std::get<std::int32_t>(data_));
        case 2: return std::to_string(std::get<std::int64_t>(data_));
        case 3: return format_double(std::get<double>(data_));
        case 4: return std::get<bool>(data_) ? "TRUE" : "FALSE";
        case 5: return std::get<std::string>(data_);
        default: return "NULL";
    }
}

std::ostream& operator<<(std::ostream& os, const Value& value) {
    return os << value.to_string();
}

bool operator==(const Value& lhs, const Value& rhs) noexcept {
    return lhs.equals(rhs);
}

bool operator!=(const Value& lhs, const Value& rhs) noexcept {
    return !lhs.equals(rhs);
}

}  // namespace minidb
