// MiniDB — ASCII-форматтер результата
//
//  Печатает таблицу рамками из `+ - |`, выравнивает числа вправо, строки
//  влево и учитывает отображаемую ширину UTF-8. Длинные значения
//  обрезаются с многоточием, чтобы рамка не «ехала».

#pragma once

#include "minidb/common/value.hpp"

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace minidb::format {

/// Отображаемая ширина строки (кириллица считается за один символ).
[[nodiscard]] std::size_t display_width(std::string_view text) noexcept;

/// Обрезать строку до `max_width` видимых символов, добавив `…`.
[[nodiscard]] std::string truncate_display(std::string_view text, std::size_t max_width);

/// Сформировать ASCII-таблицу; каждая ячейка не шире `max_width`.
[[nodiscard]] std::string format_table(const std::vector<std::string>& headers,
                                       const std::vector<std::vector<Value>>& rows,
                                       std::size_t max_width = 40);

}  // namespace minidb::format
