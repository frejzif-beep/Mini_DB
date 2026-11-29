// MiniDB — Result<T>: значение или ошибка
//
//  Обёртка для функций, которые возвращают результат либо Status.
//  Позволяет писать `return value;` / `return status;` без исключений
//  и проверять успех через `if (!result.ok())`.

#pragma once

#include "minidb/common/status.hpp"

#include <cassert>
#include <optional>
#include <type_traits>
#include <utility>

namespace minidb {

template <typename T>
class [[nodiscard]] Result {
    static_assert(!std::is_same_v<T, Status>, "Result<Status> запрещён: используйте Status");
    static_assert(!std::is_reference_v<T>, "Result<T&> запрещён: возвращайте указатель или значение");

public:
    /// Создать успешный результат со значением.
    Result(T value)  // NOLINT(google-explicit-constructor): удобный return value;
        : value_(std::move(value)) {}

    /// Создать результат с ошибкой (статус обязан быть ошибочным).
    Result(Status status)  // NOLINT(google-explicit-constructor)
        : status_(std::move(status)) {
        assert(!status_.ok() && "Result нельзя создавать из успешного Status");
    }

    /// Есть ли значение (операция успешна).
    [[nodiscard]] bool ok() const noexcept { return value_.has_value(); }

    /// То же, что ok(): позволяет писать `if (result)`.
    explicit operator bool() const noexcept { return ok(); }

    /// Статус операции: Ok, если значение получено.
    [[nodiscard]] const Status& status() const noexcept { return status_; }

    /// Ссылка на значение для изменения. Предусловие: ok().
    [[nodiscard]] T& value() & {
        assert(ok() && "обращение к значению ошибочного Result");
        return *value_;
    }

    /// Ссылка на значение только для чтения. Предусловие: ok().
    [[nodiscard]] const T& value() const& {
        assert(ok() && "обращение к значению ошибочного Result");
        return *value_;
    }

    /// Переместить значение из временного Result. Предусловие: ok().
    [[nodiscard]] T&& value() && {
        assert(ok() && "обращение к значению ошибочного Result");
        return std::move(*value_);
    }

    /// Значение либо запасной вариант, если операция завершилась ошибкой.
    template <typename U>
    [[nodiscard]] T value_or(U&& fallback) const& {
        return ok() ? *value_ : T(std::forward<U>(fallback));
    }

    /// То же, но значение перемещается из временного Result.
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
    /// Успешный результат без значения.
    Result() noexcept = default;

    /// Результат с ошибкой.
    Result(Status status)  // NOLINT(google-explicit-constructor)
        : status_(std::move(status)) {}

    /// Успешна ли операция.
    [[nodiscard]] bool ok() const noexcept { return status_.ok(); }

    /// То же, что ok(): позволяет писать `if (result)`.
    explicit operator bool() const noexcept { return ok(); }

    /// Статус операции.
    [[nodiscard]] const Status& status() const noexcept { return status_; }

private:
    Status status_;
};

}  // namespace minidb
