// ============================================================================
//  MiniDB — реализация Status
//
//  Формирование строки "E-CODE: сообщение", сравнение статусов и вывод
//  в поток. Сами коды, их имена и тексты описаны в status.hpp.
// ============================================================================

#include "minidb/common/status.hpp"

#include <format>
#include <ostream>

namespace minidb {

std::string Status::to_string() const {
    return std::format("{}: {}", code_id(), message());
}

bool operator==(const Status& lhs, const Status& rhs) noexcept {
    return lhs.code() == rhs.code() && lhs.message() == rhs.message();
}

bool operator!=(const Status& lhs, const Status& rhs) noexcept {
    return !(lhs == rhs);
}

std::ostream& operator<<(std::ostream& os, const Status& status) {
    return os << status.to_string();
}

}  // namespace minidb
