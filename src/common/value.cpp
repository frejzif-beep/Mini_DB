// MiniDB — реализация Value
//
//  Создание значений разных типов, доступ к ним, числовое сравнение
//  (INT/BIGINT точно, с участием DOUBLE — через приведение), SQL-семантика
//  NULL, полный порядок для сортировки и форматирование в текст.

#include "minidb/common/string_utils.hpp"
#include "minidb/common/value.hpp"

#include <cassert>
#include <charconv>
#include <cmath>
#include <format>
#include <limits>
#include <type_traits>
#include <utility>

namespace minidb {
namespace {

/// Лежит ли в хранилище целое число (INT или BIGINT).
bool is_integral_storage(const Value::Storage& storage) noexcept {
    return std::holds_alternative<std::int32_t>(storage) ||
           std::holds_alternative<std::int64_t>(storage);
}

/// Привести целое хранилище к int64 (для точного сравнения).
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

/// Привести числовое хранилище к double (для сравнения с DOUBLE).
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

/// Сжать произвольное число до -1, 0 или 1.
int sign(int value) noexcept {
    return (value > 0) - (value < 0);
}

/// Сравнить два числа: целые — точно, с DOUBLE — через double.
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

/// Группа типа для полного порядка: NULL < числа < BOOL < VARCHAR.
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

/// Напечатать double кратчайшим способом без потери точности ("1.5", "2").
std::string format_double(double value) {
    char buffer[64];
    const auto result = std::to_chars(buffer, buffer + sizeof(buffer), value);
    return std::string(buffer, result.ptr);
}

/// Ошибка несовместимых типов при приведении.
Status cast_type_error(TypeId source, TypeId target) {
    return Status::error(
        StatusCode::TypeMismatch,
        std::format("нельзя преобразовать {} в {}", type_name(source), type_name(target)));
}

/// Ошибка выхода значения за диапазон целевого типа.
Status cast_range_error(const Value& value, TypeId target) {
    return Status::error(StatusCode::TypeMismatch,
                         std::format("значение {} не помещается в тип {}", value.to_string(),
                                     type_name(target)));
}

/// Разобрать целое число из строки.
Result<std::int64_t> parse_integer_text(std::string_view text) {
    std::int64_t value = 0;
    const auto parsed = std::from_chars(text.data(), text.data() + text.size(), value);
    if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size()) {
        return Status::error(StatusCode::TypeMismatch,
                             std::format("строка \"{}\" не является целым числом", text));
    }
    return value;
}

/// Разобрать дробное число из строки.
Result<double> parse_double_text(std::string_view text) {
    double value = 0.0;
    const auto parsed = std::from_chars(text.data(), text.data() + text.size(), value);
    if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size()) {
        return Status::error(StatusCode::TypeMismatch,
                             std::format("строка \"{}\" не является числом", text));
    }
    return value;
}

}  // namespace

/// Создать значение INT.
Value Value::make_int(std::int32_t value) {
    return Value{Storage{value}};
}

/// Создать значение BIGINT.
Value Value::make_bigint(std::int64_t value) {
    return Value{Storage{value}};
}

/// Создать значение DOUBLE.
Value Value::make_double(double value) {
    return Value{Storage{value}};
}

/// Создать значение BOOL.
Value Value::make_bool(bool value) {
    return Value{Storage{value}};
}

/// Создать строку, переместив готовый std::string внутрь.
Value Value::make_varchar(std::string value) {
    return Value{Storage{std::move(value)}};
}

/// Создать строку, скопировав string_view.
Value Value::make_varchar(std::string_view value) {
    return Value{Storage{std::string(value)}};
}

/// Создать строку из C-литерала.
Value Value::make_varchar(const char* value) {
    return Value{Storage{std::string(value)}};
}

/// Проверить, что значение — NULL.
bool Value::is_null() const noexcept {
    return std::holds_alternative<std::monostate>(data_);
}

/// Вернуть тип по номеру альтернативы в variant.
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

/// Взять значение как INT (тип должен совпадать).
std::int32_t Value::as_int() const {
    return std::get<std::int32_t>(data_);
}

/// Взять значение как BIGINT (тип должен совпадать).
std::int64_t Value::as_bigint() const {
    return std::get<std::int64_t>(data_);
}

/// Привести число к double (INT, BIGINT, DOUBLE, BOOL).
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

/// Взять значение как BOOL (тип должен совпадать).
bool Value::as_bool() const {
    return std::get<bool>(data_);
}

/// Взять значение как строку (тип должен совпадать).
const std::string& Value::as_varchar() const {
    return std::get<std::string>(data_);
}

/// Сравнить по правилам SQL: NULL и несовместимые типы дают nullopt.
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

/// Упорядочить значения полностью: сначала по группе типа, затем внутри неё.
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

/// Равенство: только когда compare() дал ровно 0.
bool Value::equals(const Value& other) const noexcept {
    const auto ordering = compare(other);
    return ordering.has_value() && *ordering == 0;
}

/// Текстовое представление: NULL, число, TRUE/FALSE или строка.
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

/// Привести значение к другому типу по правилам SQL.
Result<Value> Value::cast_to(TypeId target) const {
    if (!is_valid(target)) {
        return Status::error(StatusCode::TypeMismatch, "недопустимый целевой тип");
    }
    if (is_null()) {
        return Value::null();
    }

    const TypeId source = type();
    if (source == target) {
        return *this;
    }

    switch (target) {
        case TypeId::Int: {
            std::int64_t integer = 0;
            if (source == TypeId::BigInt) {
                integer = as_bigint();
            } else if (source == TypeId::Bool) {
                integer = as_bool() ? 1 : 0;
            } else if (source == TypeId::Double) {
                const double number = as_double();
                if (!std::isfinite(number) ||
                    number < static_cast<double>(std::numeric_limits<std::int32_t>::min()) ||
                    number > static_cast<double>(std::numeric_limits<std::int32_t>::max())) {
                    return cast_range_error(*this, target);
                }
                integer = static_cast<std::int64_t>(number);
            } else if (source == TypeId::Varchar) {
                auto parsed = parse_integer_text(as_varchar());
                if (!parsed.ok()) {
                    return parsed.status();
                }
                integer = parsed.value();
            } else {
                return cast_type_error(source, target);
            }

            if (integer < std::numeric_limits<std::int32_t>::min() ||
                integer > std::numeric_limits<std::int32_t>::max()) {
                return cast_range_error(*this, target);
            }
            return Value::make_int(static_cast<std::int32_t>(integer));
        }
        case TypeId::BigInt: {
            if (source == TypeId::Int) {
                return Value::make_bigint(static_cast<std::int64_t>(as_int()));
            }
            if (source == TypeId::Bool) {
                return Value::make_bigint(as_bool() ? 1 : 0);
            }
            if (source == TypeId::Double) {
                const double number = as_double();
                if (!std::isfinite(number) ||
                    number < static_cast<double>(std::numeric_limits<std::int64_t>::min()) ||
                    number > static_cast<double>(std::numeric_limits<std::int64_t>::max())) {
                    return cast_range_error(*this, target);
                }
                return Value::make_bigint(static_cast<std::int64_t>(number));
            }
            if (source == TypeId::Varchar) {
                auto parsed = parse_integer_text(as_varchar());
                if (!parsed.ok()) {
                    return parsed.status();
                }
                return Value::make_bigint(parsed.value());
            }
            return cast_type_error(source, target);
        }
        case TypeId::Double: {
            if (is_numeric(source) || source == TypeId::Bool) {
                return Value::make_double(as_double());
            }
            if (source == TypeId::Varchar) {
                auto parsed = parse_double_text(as_varchar());
                if (!parsed.ok()) {
                    return parsed.status();
                }
                return Value::make_double(parsed.value());
            }
            return cast_type_error(source, target);
        }
        case TypeId::Bool: {
            if (source == TypeId::Varchar) {
                const std::string& text = as_varchar();
                if (iequals(text, "true") || text == "1") {
                    return Value::make_bool(true);
                }
                if (iequals(text, "false") || text == "0") {
                    return Value::make_bool(false);
                }
                return Status::error(
                    StatusCode::TypeMismatch,
                    std::format("строка \"{}\" не является логическим значением", text));
            }
            if (is_numeric(source)) {
                return Value::make_bool(as_double() != 0.0);
            }
            return cast_type_error(source, target);
        }
        case TypeId::Varchar:
            return Value::make_varchar(to_string());
        case TypeId::Invalid:
            break;
    }

    return cast_type_error(source, target);
}

/// Литерал для SQL: NULL, TRUE/FALSE, число или строка в кавычках.
std::string Value::to_sql_literal() const {
    if (is_null()) {
        return "NULL";
    }
    if (type() == TypeId::Varchar) {
        std::string result;
        result.reserve(as_varchar().size() + 2);
        result += '\'';
        for (const char c : as_varchar()) {
            if (c == '\'') {
                result += "''";
            } else {
                result += c;
            }
        }
        result += '\'';
        return result;
    }
    return to_string();
}

/// Напечатать значение в поток.
std::ostream& operator<<(std::ostream& os, const Value& value) {
    return os << value.to_string();
}

/// Сравнить значения на равенство по SQL-правилам.
bool operator==(const Value& lhs, const Value& rhs) noexcept {
    return lhs.equals(rhs);
}

/// Сравнить значения на неравенство по SQL-правилам.
bool operator!=(const Value& lhs, const Value& rhs) noexcept {
    return !lhs.equals(rhs);
}

}  // namespace minidb
