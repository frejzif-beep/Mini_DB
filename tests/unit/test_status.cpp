// ============================================================================
//  Тесты: Status и Result
//
//  Проверяют успешный и ошибочный статус, ID и тексты кодов, а также
//  хранение значения и ошибки в Result<T>.
// ============================================================================

#include "framework.hpp"

#include "minidb/common/result.hpp"
#include "minidb/common/status.hpp"

#include <string>
#include <string_view>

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

/// Своё сообщение сохраняется и попадает в строку вывода.
MINIDB_TEST(status, error_keeps_custom_message) {
    const Status status = Status::error(StatusCode::ParseError, "ожидалась ';'");
    CHECK_EQ(status.code_id(), std::string_view{"E-PARSE-01"});
    CHECK_EQ(status.message(), std::string_view{"ожидалась ';'"});
    CHECK_EQ(status.to_string(), std::string{"E-PARSE-01: ожидалась ';'"});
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
