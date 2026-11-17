// ============================================================================
//  MiniDB — Value: значение одного поля
//
//  Одно значение кортежа: NULL, INT, BIGINT, DOUBLE, BOOL или VARCHAR.
//  Реализует SQL-семантику сравнения (NULL несравним), полный порядок
//  для сортировки и индексов, равенство и текстовое представление.
// ============================================================================

#pragma once

#include "minidb/common/type_id.hpp"

#include <compare>
#include <cstdint>
#include <optional>
#include <ostream>
#include <string>
#include <string_view>
#include <variant>

namespace minidb {

/// Значение одного поля кортежа.
///
/// NULL представлен `std::monostate`. Числа разных типов сравнимы между собой
/// (INT/BIGINT сравниваются точно, при участии DOUBLE — через приведение к double).
class [[nodiscard]] Value {
public:
    using Storage =
        std::variant<std::monostate, std::int32_t, std::int64_t, double, bool, std::string>;

    Value() noexcept = default;

    [[nodiscard]] static Value null() noexcept { return Value{}; }
    [[nodiscard]] static Value make_int(std::int32_t value);
    [[nodiscard]] static Value make_bigint(std::int64_t value);
    [[nodiscard]] static Value make_double(double value);
    [[nodiscard]] static Value make_bool(bool value);
    [[nodiscard]] static Value make_varchar(std::string value);
    [[nodiscard]] static Value make_varchar(std::string_view value);
    [[nodiscard]] static Value make_varchar(const char* value);

    [[nodiscard]] bool is_null() const noexcept;
    [[nodiscard]] TypeId type() const noexcept;

    /// Доступ к значению конкретного типа. Нарушение типа — ошибка программиста.
    [[nodiscard]] std::int32_t as_int() const;
    [[nodiscard]] std::int64_t as_bigint() const;
    [[nodiscard]] double as_double() const;
    [[nodiscard]] bool as_bool() const;
    [[nodiscard]] const std::string& as_varchar() const;

    /// SQL-семантика сравнения:
    ///  * если хотя бы одна сторона NULL — результат не определён (`std::nullopt`);
    ///  * числа сравниваются между собой с учётом типа;
    ///  * BOOL с BOOL и VARCHAR с VARCHAR — естественный порядок;
    ///  * разные нечисловые типы несравнимы (`std::nullopt`).
    ///
    /// Возвращает -1, 0 или 1.
    [[nodiscard]] std::optional<int> compare(const Value& other) const noexcept;

    /// Полный детерминированный порядок для сортировки и индексов:
    /// NULL < числа < BOOL < VARCHAR. Внутри группы — естественный порядок.
    [[nodiscard]] std::strong_ordering total_order(const Value& other) const noexcept;

    /// Равенство по SQL: NULL не равен ничему, включая NULL.
    [[nodiscard]] bool equals(const Value& other) const noexcept;

    /// Текстовое представление для вывода: NULL, 42, 1.5, TRUE, текст.
    [[nodiscard]] std::string to_string() const;

private:
    explicit Value(Storage storage) : data_(std::move(storage)) {}

    Storage data_;
};

std::ostream& operator<<(std::ostream& os, const Value& value);

[[nodiscard]] bool operator==(const Value& lhs, const Value& rhs) noexcept;
[[nodiscard]] bool operator!=(const Value& lhs, const Value& rhs) noexcept;

}  // namespace minidb
