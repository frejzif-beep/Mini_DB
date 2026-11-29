// MiniDB — Value: значение одного поля
//
//  Одно значение кортежа: NULL, INT, BIGINT, DOUBLE, BOOL или VARCHAR.
//  Реализует SQL-семантику сравнения (NULL несравним), полный порядок
//  для сортировки и индексов, равенство и текстовое представление.

#pragma once

#include "minidb/common/result.hpp"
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

    /// Создать NULL.
    Value() noexcept = default;

    /// Значение NULL.
    [[nodiscard]] static Value null() noexcept { return Value{}; }

    /// Значение типа INT.
    [[nodiscard]] static Value make_int(std::int32_t value);

    /// Значение типа BIGINT.
    [[nodiscard]] static Value make_bigint(std::int64_t value);

    /// Значение типа DOUBLE.
    [[nodiscard]] static Value make_double(double value);

    /// Значение типа BOOL.
    [[nodiscard]] static Value make_bool(bool value);

    /// Строковое значение из готовой строки (перемещает её внутрь).
    [[nodiscard]] static Value make_varchar(std::string value);

    /// Строковое значение из строкового представления (копирует).
    [[nodiscard]] static Value make_varchar(std::string_view value);

    /// Строковое значение из C-строки (литералы).
    [[nodiscard]] static Value make_varchar(const char* value);

    /// Это NULL?
    [[nodiscard]] bool is_null() const noexcept;

    /// Тип хранимого значения (Invalid для NULL).
    [[nodiscard]] TypeId type() const noexcept;

    /// Доступ к значению конкретного типа. Нарушение типа — ошибка программиста.
    [[nodiscard]] std::int32_t as_int() const;

    /// 64-битное целое значение.
    [[nodiscard]] std::int64_t as_bigint() const;

    /// Число с плавающей точкой (целые и BOOL тоже приводятся к double).
    [[nodiscard]] double as_double() const;

    /// Логическое значение.
    [[nodiscard]] bool as_bool() const;

    /// Строковое значение.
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

    /// Привести значение к типу `target` (SQL-преобразование).
    ///
    /// NULL остаётся NULL; числа преобразуются между INT/BIGINT/DOUBLE,
    /// BOOL приводится к 0/1 и обратно, строка — к тексту, а строковые
    /// литералы разбираются в числа и BOOL. При невозможности — TypeMismatch.
    [[nodiscard]] Result<Value> cast_to(TypeId target) const;

    /// Литерал для SQL: NULL, TRUE/FALSE, число или строка в кавычках.
    [[nodiscard]] std::string to_sql_literal() const;

    /// Равенство по SQL: NULL не равен ничему, включая NULL.
    [[nodiscard]] bool equals(const Value& other) const noexcept;

    /// Текстовое представление для вывода: NULL, 42, 1.5, TRUE, текст.
    [[nodiscard]] std::string to_string() const;

private:
    /// Внутренний конструктор из готового хранилища.
    explicit Value(Storage storage) : data_(std::move(storage)) {}

    Storage data_;
};

/// Печать значения в поток.
std::ostream& operator<<(std::ostream& os, const Value& value);

/// Равенство значений по SQL-правилам (см. Value::equals).
[[nodiscard]] bool operator==(const Value& lhs, const Value& rhs) noexcept;

/// Неравенство значений по SQL-правилам.
[[nodiscard]] bool operator!=(const Value& lhs, const Value& rhs) noexcept;

}  // namespace minidb
