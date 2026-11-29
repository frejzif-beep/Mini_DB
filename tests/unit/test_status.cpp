// ============================================================================
//  Тесты: Status и Result
//
//  Проверяют успешный и ошибочный статус, ID и тексты кодов, сравнение,
//  а также хранение значения и ошибки в Result<T> и Result<void>.
// ============================================================================

#include "framework.hpp"

#include "minidb/common/result.hpp"
#include "minidb/common/status.hpp"

#include <string>
#include <string_view>
#include <utility>

using minidb::Result;
using minidb::Status;
using minidb::StatusCode;

/// Успешный статус по умолчанию: ok(), код Ok, понятный текст.
MINIDB_TEST(status, ok_status) {
    const Status status;
    CHECK(status.ok());
    CHECK_TRUE(static_cast<bool>(status));
    CHECK_EQ(status.code(), StatusCode::Ok);
    CHECK_EQ(status.code_id(), std::string_view{"OK"});
    CHECK_EQ(status.message(), std::string_view{"успех"});
    CHECK_EQ(status.to_string(), std::string{"OK: успех"});
}

/// Фабрика success() даёт тот же успешный статус.
MINIDB_TEST(status, success_factory) {
    CHECK(Status::success().ok());
    CHECK_EQ(Status::success(), Status{});
}

/// Ошибка без своего текста берёт стандартный текст кода.
MINIDB_TEST(status, error_uses_default_message) {
    const Status status = Status::error(StatusCode::TableNotFound);
    CHECK_FALSE(status.ok());
    CHECK_FALSE(static_cast<bool>(status));
    CHECK_EQ(status.code_name(), std::string_view{"TableNotFound"});
    CHECK_EQ(status.code_id(), std::string_view{"E-TABLE-01"});
    CHECK_EQ(status.message(), std::string_view{"таблица не найдена"});
}

/// Своё сообщение сохраняется и попадает в строку вывода.
MINIDB_TEST(status, error_keeps_custom_message) {
    const Status status = Status::error(StatusCode::ParseError, "ожидалась ';'");
    CHECK_EQ(status.code_id(), std::string_view{"E-PARSE-01"});
    CHECK_EQ(status.message(), std::string_view{"ожидалась ';'"});
    CHECK_EQ(status.to_string(), std::string{"E-PARSE-01: ожидалась ';'"});
}

/// Сравнение учитывает и код, и текст.
MINIDB_TEST(status, equality) {
    CHECK(Status::error(StatusCode::TableNotFound) == Status::error(StatusCode::TableNotFound));
    CHECK(Status::error(StatusCode::TableNotFound) !=
          Status::error(StatusCode::TableNotFound, "нет такой таблицы"));
    CHECK(Status::error(StatusCode::TableNotFound) != Status::error(StatusCode::IndexNotFound));
    CHECK_EQ(Status{}, Status::success());
}

/// Result<T> хранит значение и сообщает успех.
MINIDB_TEST(result, holds_value) {
    const Result<int> result = 42;
    CHECK(result.ok());
    CHECK_TRUE(static_cast<bool>(result));
    CHECK_EQ(result.value(), 42);
    CHECK(result.status().ok());
}

/// Result<T> хранит ошибку и умеет вернуть запасное значение.
MINIDB_TEST(result, holds_error) {
    const Result<int> result = Status::error(StatusCode::InvalidArgument, "плохой аргумент");
    CHECK_FALSE(result.ok());
    CHECK_FALSE(static_cast<bool>(result));
    CHECK_EQ(result.status().code(), StatusCode::InvalidArgument);
    CHECK_EQ(result.status().message(), std::string_view{"плохой аргумент"});
    CHECK_EQ(result.value_or(7), 7);
}

/// Значение можно переместить из временного Result.
MINIDB_TEST(result, moves_string_value) {
    Result<std::string> result = std::string("привет");
    CHECK_EQ(result.value(), std::string{"привет"});
    const std::string taken = std::move(result).value();
    CHECK_EQ(taken, std::string{"привет"});
}

/// Result<void> хранит только статус.
MINIDB_TEST(result, void_specialization) {
    const Result<void> good;
    CHECK(good.ok());
    CHECK(good.status().ok());

    const Result<void> bad = Status::error(StatusCode::NotImplemented);
    CHECK_FALSE(bad.ok());
    CHECK_EQ(bad.status().code(), StatusCode::NotImplemented);
}
