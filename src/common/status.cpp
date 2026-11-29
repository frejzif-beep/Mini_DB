// MiniDB — реализация Status
//
//  Формирование строки "E-CODE: сообщение", сравнение статусов и вывод
//  в поток. Сами коды, их имена и тексты описаны в status.hpp.
#include "minidb/common/status.hpp"

#include <format>
#include <ostream>

namespace minidb {

/// Собрать строку вида "E-TABLE-01: таблица не найдена".
std::string Status::to_string() const {
    return std::format("{}: {}", code_id(), message());
}

/// Статусы равны, если совпадают код и текст сообщения.
bool operator==(const Status& lhs, const Status& rhs) noexcept {
    return lhs.code() == rhs.code() && lhs.message() == rhs.message();
}

/// Статусы различаются, если отличается код или текст.
bool operator!=(const Status& lhs, const Status& rhs) noexcept {
    return !(lhs == rhs);
}

/// Напечатать статус в поток в пользовательском виде.
std::ostream& operator<<(std::ostream& os, const Status& status) {
    return os << status.to_string();
}

}  // namespace minidb
