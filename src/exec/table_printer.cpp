// MiniDB — реализация ASCII-форматтера
//
//  Ширина колонки — максимум из заголовка и обрезанных значений, но не
//  больше max_width. Числа выравниваются вправо, остальные значения — влево.
//  Рамки состоят только из ASCII-символов, поэтому старые консоли Windows
//  не ломаются.

#include "minidb/exec/table_printer.hpp"

#include "minidb/common/string_utils.hpp"

#include <algorithm>
#include <string>
#include <vector>

namespace minidb::format {
namespace {

/// Длина UTF-8 символа по первому байту (1..4).
std::size_t utf8_char_length(unsigned char first) noexcept {
    if ((first & 0x80u) == 0) {
        return 1;
    }
    if ((first & 0xE0u) == 0xC0u) {
        return 2;
    }
    if ((first & 0xF0u) == 0xE0u) {
        return 3;
    }
    if ((first & 0xF8u) == 0xF0u) {
        return 4;
    }
    return 1;
}

/// Числовое значение выравнивается вправо.
bool is_right_aligned(const Value& value) {
    return !value.is_null() && is_numeric(value.type());
}

/// Дополнить строку пробелами слева/справа до нужной ширины.
std::string pad(std::string_view text, std::size_t width, bool right_aligned) {
    const std::size_t visible = display_width(text);
    if (visible >= width) {
        return std::string(text);
    }
    const std::string spaces(width - visible, ' ');
    return right_aligned ? spaces + std::string(text) : std::string(text) + spaces;
}

/// Разделительная линия таблицы.
std::string border(const std::vector<std::size_t>& widths) {
    std::string line;
    for (const std::size_t width : widths) {
        line += '+';
        line.append(width + 2, '-');
    }
    line += "+\n";
    return line;
}

/// Строка таблицы.
std::string row_line(const std::vector<std::string>& cells,
                     const std::vector<std::size_t>& widths,
                     const std::vector<bool>& right_aligned) {
    std::string line;
    for (std::size_t i = 0; i < widths.size(); ++i) {
        line += "| ";
        line += pad(cells[i], widths[i], right_aligned[i]);
        line += ' ';
    }
    line += "|\n";
    return line;
}

}  // namespace

/// Отображаемая ширина строки.
std::size_t display_width(std::string_view text) noexcept {
    return utf8_length(text);
}

/// Обрезать строку до max_width видимых символов.
std::string truncate_display(std::string_view text, std::size_t max_width) {
    if (display_width(text) <= max_width) {
        return std::string(text);
    }
    if (max_width == 0) {
        return {};
    }
    if (max_width == 1) {
        return "…";
    }

    std::string result;
    std::size_t visible = 0;
    for (std::size_t i = 0; i < text.size() && visible < max_width - 1;) {
        const std::size_t length = utf8_char_length(static_cast<unsigned char>(text[i]));
        if (i + length > text.size()) {
            break;
        }
        result.append(text.substr(i, length));
        i += length;
        ++visible;
    }
    result += "…";
    return result;
}

/// Сформировать ASCII-таблицу.
std::string format_table(const std::vector<std::string>& headers,
                         const std::vector<std::vector<Value>>& rows,
                         std::size_t max_width) {
    if (headers.empty()) {
        return {};
    }

    std::vector<std::size_t> widths(headers.size(), 0);
    for (std::size_t i = 0; i < headers.size(); ++i) {
        widths[i] = std::min(max_width, display_width(headers[i]));
    }

    std::vector<std::vector<std::string>> rendered;
    rendered.reserve(rows.size());
    for (const std::vector<Value>& row : rows) {
        std::vector<std::string> cells;
        cells.reserve(headers.size());
        for (std::size_t i = 0; i < headers.size(); ++i) {
            const std::string text = i < row.size() ? row[i].to_string() : std::string{"NULL"};
            std::string cell = truncate_display(text, max_width);
            widths[i] = std::max(widths[i], display_width(cell));
            cells.push_back(std::move(cell));
        }
        rendered.push_back(std::move(cells));
    }

    std::vector<bool> header_alignment(headers.size(), false);
    std::vector<bool> row_alignment(headers.size(), false);

    std::string result = border(widths);
    result += row_line(headers, widths, header_alignment);

    if (rendered.empty()) {
        result += border(widths);
        return result;
    }

    result += border(widths);
    for (std::size_t r = 0; r < rendered.size(); ++r) {
        for (std::size_t c = 0; c < headers.size(); ++c) {
            row_alignment[c] = c < rows[r].size() && is_right_aligned(rows[r][c]);
        }
        result += row_line(rendered[r], widths, row_alignment);
    }
    result += border(widths);
    return result;
}

}  // namespace minidb::format
