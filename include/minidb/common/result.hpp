// ============================================================================
//  MiniDB — Result<T>: значение или ошибка
//
//  Обёртка для функций, которые возвращают результат либо Status.
//  Позволяет писать `return value;` / `return status;` без исключений
//  и проверять успех через `if (!result.ok())`.
// ============================================================================

#pragma once

#include "minidb/common/status.hpp"

#include <cassert>
#include <optional>
#include <type_traits>
#include <utility>

namespace minidb {

/// Значение или ошибка.
///
/// Использование:
///     Result<int> parse_number(std::string_view text);
///
///     auto result = parse_number("42");
///     if (!result.ok()) {
///         log::error("{}", result.status());
///         return result.status();
///     }
///     const int value = result.value();
///
/// Для функций без возвращаемого значения используется Status напрямую.
template <typename T>
class [[nodiscard]] Result {
    static_assert(!std::is_same_v<T, Status>, "Result<Status> запрещён: используйте Status");
    static_assert(!std::is_reference_v<T>, "Result<T&> запрещён: возвращайте указатель или значение");

public:
    Result(T value)  // NOLINT(google-explicit-constructor): удобный return value;
        : value_(std::move(value)) {}

    Result(Status status)  // NOLINT(google-explicit-constructor)
        : status_(std::move(status)) {
        assert(!status_.ok() && "Result нельзя создавать из успешного Status");
    }

    [[nodiscard]] bool ok() const noexcept { return value_.has_value(); }

    explicit operator bool() const noexcept { return ok(); }

    /// Статус операции: Ok, если значение получено.
    [[nodiscard]] const Status& status() const noexcept { return status_; }

    /// Доступ к значению. Предусловие: ok() == true.
    [[nodiscard]] T& value() & {
        assert(ok() && "обращение к значению ошибочного Result");
        return *value_;
    }

    [[nodiscard]] const T& value() const& {
        assert(ok() && "обращение к значению ошибочного Result");
        return *value_;
    }

    [[nodiscard]] T&& value() && {
        assert(ok() && "обращение к значению ошибочного Result");
        return std::move(*value_);
    }

    /// Значение либо запасной вариант, если операция завершилась ошибкой.
    template <typename U>
    [[nodiscard]] T value_or(U&& fallback) const& {
        return ok() ? *value_ : T(std::forward<U>(fallback));
    }

    template <typename U>
    [[nodiscard]] T value_or(U&& fallback) && {
        return ok() ? std::move(*value_) : T(std::forward<U>(fallback));
    }

private:
    std::optional<T> value_;
    Status status_;
};

/// Специализация для операций без возвращаемого значения.
template <>
class [[nodiscard]] Result<void> {
public:
    Result() noexcept = default;

    Result(Status status)  // NOLINT(google-explicit-constructor)
        : status_(std::move(status)) {}

    [[nodiscard]] bool ok() const noexcept { return status_.ok(); }

    explicit operator bool() const noexcept { return ok(); }

    [[nodiscard]] const Status& status() const noexcept { return status_; }

private:
    Status status_;
};

}  // namespace minidb
