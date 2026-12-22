// MiniDB — коды ошибок и тип Status
//
//  Здесь описаны все коды ошибок системы (StatusCode) с именами,
//  пользовательскими ID вида "E-TABLE-01" и текстами на русском, а также
//  класс Status — результат операции, который вместо исключений переносит
//  код ошибки и необязательное пояснение.

#pragma once

#include <cstdint>
#include <iosfwd>
#include <ostream>
#include <string>
#include <string_view>
#include <utility>

namespace minidb {

/// Устойчивые коды ошибок MiniDB.
///
/// Коды группируются по подсистемам: IO, SQL (разбор), каталог, ограничения,
/// транзакции, буферный пул. Конкретное значение enum не является частью
/// формата файла БД и может меняться между версиями.
enum class StatusCode : std::uint8_t {
    Ok = 0,

    // Общие / внутренние
    Unknown,
    NotImplemented,
    InvalidArgument,
    OutOfMemory,
    Internal,

    // Ввод-вывод и файлы
    IoError,
    FileNotFound,
    FileExists,
    FileCorrupted,

    // SQL: разбор
    ParseError,

    // Каталог
    TableNotFound,
    TableAlreadyExists,
    ColumnNotFound,
    DuplicateColumn,
    IndexNotFound,
    IndexAlreadyExists,

    // Типы и ограничения
    TypeMismatch,
    ConstraintViolation,
    NullConstraintViolation,
    UniqueConstraintViolation,

    // Транзакции и конкурентность
    TransactionAlreadyActive,
    NoActiveTransaction,
    LockTimeout,
    DeadlockDetected,

    // Хранилище
    BufferPoolFull,
    PageNotFound,
    PageFull,
};

/// Короткое английское имя кода (для логов и отладки).
[[nodiscard]] constexpr std::string_view status_code_name(StatusCode code) noexcept {
    switch (code) {
        case StatusCode::Ok: return "Ok";
        case StatusCode::Unknown: return "Unknown";
        case StatusCode::NotImplemented: return "NotImplemented";
        case StatusCode::InvalidArgument: return "InvalidArgument";
        case StatusCode::OutOfMemory: return "OutOfMemory";
        case StatusCode::Internal: return "Internal";
        case StatusCode::IoError: return "IoError";
        case StatusCode::FileNotFound: return "FileNotFound";
        case StatusCode::FileExists: return "FileExists";
        case StatusCode::FileCorrupted: return "FileCorrupted";
        case StatusCode::ParseError: return "ParseError";
        case StatusCode::TableNotFound: return "TableNotFound";
        case StatusCode::TableAlreadyExists: return "TableAlreadyExists";
        case StatusCode::ColumnNotFound: return "ColumnNotFound";
        case StatusCode::DuplicateColumn: return "DuplicateColumn";
        case StatusCode::IndexNotFound: return "IndexNotFound";
        case StatusCode::IndexAlreadyExists: return "IndexAlreadyExists";
        case StatusCode::TypeMismatch: return "TypeMismatch";
        case StatusCode::ConstraintViolation: return "ConstraintViolation";
        case StatusCode::NullConstraintViolation: return "NullConstraintViolation";
        case StatusCode::UniqueConstraintViolation: return "UniqueConstraintViolation";
        case StatusCode::TransactionAlreadyActive: return "TransactionAlreadyActive";
        case StatusCode::NoActiveTransaction: return "NoActiveTransaction";
        case StatusCode::LockTimeout: return "LockTimeout";
        case StatusCode::DeadlockDetected: return "DeadlockDetected";
        case StatusCode::BufferPoolFull: return "BufferPoolFull";
        case StatusCode::PageNotFound: return "PageNotFound";
        case StatusCode::PageFull: return "PageFull";
    }
    return "Unknown";
}

/// Пользовательский идентификатор кода: "E-TABLE-01".
[[nodiscard]] constexpr std::string_view status_code_id(StatusCode code) noexcept {
    switch (code) {
        case StatusCode::Ok: return "OK";
        case StatusCode::Unknown: return "E-INT-99";
        case StatusCode::NotImplemented: return "E-INT-02";
        case StatusCode::InvalidArgument: return "E-ARG-01";
        case StatusCode::OutOfMemory: return "E-MEM-01";
        case StatusCode::Internal: return "E-INT-01";
        case StatusCode::IoError: return "E-IO-01";
        case StatusCode::FileNotFound: return "E-IO-02";
        case StatusCode::FileExists: return "E-IO-03";
        case StatusCode::FileCorrupted: return "E-IO-04";
        case StatusCode::ParseError: return "E-PARSE-01";
        case StatusCode::TableNotFound: return "E-TABLE-01";
        case StatusCode::TableAlreadyExists: return "E-TABLE-02";
        case StatusCode::ColumnNotFound: return "E-COL-01";
        case StatusCode::DuplicateColumn: return "E-COL-02";
        case StatusCode::IndexNotFound: return "E-INDEX-01";
        case StatusCode::IndexAlreadyExists: return "E-INDEX-02";
        case StatusCode::TypeMismatch: return "E-TYPE-01";
        case StatusCode::ConstraintViolation: return "E-CONST-01";
        case StatusCode::NullConstraintViolation: return "E-CONST-02";
        case StatusCode::UniqueConstraintViolation: return "E-CONST-03";
        case StatusCode::TransactionAlreadyActive: return "E-TXN-01";
        case StatusCode::NoActiveTransaction: return "E-TXN-02";
        case StatusCode::LockTimeout: return "E-TXN-03";
        case StatusCode::DeadlockDetected: return "E-TXN-04";
        case StatusCode::BufferPoolFull: return "E-BUF-01";
        case StatusCode::PageNotFound: return "E-BUF-02";
        case StatusCode::PageFull: return "E-PAGE-01";
    }
    return "E-INT-99";
}

/// Стандартный текст ошибки на русском языке.
[[nodiscard]] constexpr std::string_view status_code_default_message(StatusCode code) noexcept {
    switch (code) {
        case StatusCode::Ok: return "успех";
        case StatusCode::Unknown: return "неизвестная ошибка";
        case StatusCode::NotImplemented: return "функциональность ещё не реализована";
        case StatusCode::InvalidArgument: return "некорректный аргумент";
        case StatusCode::OutOfMemory: return "недостаточно памяти";
        case StatusCode::Internal: return "внутренняя ошибка";
        case StatusCode::IoError: return "ошибка ввода-вывода";
        case StatusCode::FileNotFound: return "файл не найден";
        case StatusCode::FileExists: return "файл уже существует";
        case StatusCode::FileCorrupted: return "файл повреждён";
        case StatusCode::ParseError: return "синтаксическая ошибка";
        case StatusCode::TableNotFound: return "таблица не найдена";
        case StatusCode::TableAlreadyExists: return "таблица уже существует";
        case StatusCode::ColumnNotFound: return "колонка не найдена";
        case StatusCode::DuplicateColumn: return "колонка уже существует";
        case StatusCode::IndexNotFound: return "индекс не найден";
        case StatusCode::IndexAlreadyExists: return "индекс уже существует";
        case StatusCode::TypeMismatch: return "несовместимые типы";
        case StatusCode::ConstraintViolation: return "нарушено ограничение";
        case StatusCode::NullConstraintViolation: return "нарушено ограничение NOT NULL";
        case StatusCode::UniqueConstraintViolation: return "нарушено ограничение уникальности";
        case StatusCode::TransactionAlreadyActive: return "транзакция уже активна";
        case StatusCode::NoActiveTransaction: return "нет активной транзакции";
        case StatusCode::LockTimeout: return "превышено время ожидания блокировки";
        case StatusCode::DeadlockDetected: return "обнаружена взаимная блокировка";
        case StatusCode::BufferPoolFull: return "буферный пул заполнен";
        case StatusCode::PageNotFound: return "страница не найдена";
        case StatusCode::PageFull: return "на странице недостаточно места";
    }
    return "неизвестная ошибка";
}

/// Печать кода ошибки в поток (имя кода без текста).
inline std::ostream& operator<<(std::ostream& os, StatusCode code) {
    return os << status_code_name(code);
}

/// Результат операции: либо успех, либо код ошибки с необязательным текстом.
///
/// Исключения в горячем пути не используются: все ожидаемые ошибки передаются
/// через Status. Объект дешёвый: код + строка (обычно пустая, SSO).
class [[nodiscard]] Status {
public:
    /// Успешный статус.
    Status() noexcept = default;

    /// Статус с кодом и необязательным текстом ошибки.
    Status(StatusCode code, std::string message = {}) noexcept
        : code_(code), message_(std::move(message)) {}

    /// Успешный статус (эквивалент Status{}).
    [[nodiscard]] static Status success() noexcept { return Status{}; }

    /// Статус-ошибка с кодом и необязательным пояснением.
    [[nodiscard]] static Status error(StatusCode code, std::string message = {}) {
        return Status{code, std::move(message)};
    }

    /// Успешно ли завершилась операция.
    [[nodiscard]] bool ok() const noexcept { return code_ == StatusCode::Ok; }

    /// То же, что ok(): позволяет писать `if (status)`.
    explicit operator bool() const noexcept { return ok(); }

    /// Код ошибки.
    [[nodiscard]] StatusCode code() const noexcept { return code_; }

    /// Короткое английское имя кода.
    [[nodiscard]] std::string_view code_name() const noexcept { return status_code_name(code_); }

    /// Пользовательский ID вида "E-TABLE-01".
    [[nodiscard]] std::string_view code_id() const noexcept { return status_code_id(code_); }

    /// Пользовательское сообщение, если задано, иначе стандартное для кода.
    [[nodiscard]] std::string_view message() const noexcept {
        return message_.empty() ? status_code_default_message(code_) : std::string_view{message_};
    }

    /// Строка для вывода пользователю: "E-TABLE-01: таблица не найдена".
    [[nodiscard]] std::string to_string() const;

private:
    StatusCode code_ = StatusCode::Ok;
    std::string message_;
};
// перегрузки оператора
/// Статусы равны, если совпадают код и текст.
[[nodiscard]] bool operator==(const Status& lhs, const Status& rhs) noexcept;

/// Статусы различаются, если отличается код или текст.
[[nodiscard]] bool operator!=(const Status& lhs, const Status& rhs) noexcept;

/// Печать статуса в поток.
std::ostream& operator<<(std::ostream& os, const Status& status);

}
