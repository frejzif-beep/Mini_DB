// MiniDB — небольшие строковые утилиты
//
//  Приведение ASCII к нижнему регистру, сравнение без учёта регистра,
//  обрезка пробелов и подсчёт видимых символов UTF-8. Нужны каталогу,
//  схемам и проверкам ограничений.

#pragma once

#include <cstddef>
#include <string>
#include <string_view>

namespace minidb {

/// Привести один ASCII-символ к нижнему регистру.
inline char to_lower_ascii_char(char c) noexcept {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

/// Привести ASCII-строку к нижнему регистру (байты UTF-8 не меняются).
inline std::string to_lower_ascii(std::string_view text) {
    std::string result;
    result.reserve(text.size());
    for (const char c : text) {
        result += to_lower_ascii_char(c);
    }
    return result;
}

/// Сравнить строки без учёта регистра ASCII.
inline bool iequals(std::string_view lhs, std::string_view rhs) noexcept {
    if (lhs.size() != rhs.size()) {
        return false;
    }
    for (std::size_t i = 0; i < lhs.size(); ++i) {
        if (to_lower_ascii_char(lhs[i]) != to_lower_ascii_char(rhs[i])) {
            return false;
        }
    }
    return true;
}

/// Убрать пробельные символы по краям.
inline std::string trim_copy(std::string_view text) {
    std::size_t begin = 0;
    std::size_t end = text.size();
    while (begin < end && (text[begin] == ' ' || text[begin] == '\t' || text[begin] == '\r' ||
                           text[begin] == '\n')) {
        ++begin;
    }
    while (end > begin && (text[end - 1] == ' ' || text[end - 1] == '\t' ||
                           text[end - 1] == '\r' || text[end - 1] == '\n')) {
        --end;
    }
    return std::string{text.substr(begin, end - begin)};
}

/// Количество видимых символов UTF-8 (байты-продолжения не считаются).
inline std::size_t utf8_length(std::string_view text) noexcept {
    std::size_t count = 0;
    for (const char c : text) {
        if ((static_cast<unsigned char>(c) & 0xC0) != 0x80) {
            ++count;
        }
    }
    return count;
}

}  // namespace minidb
