// ============================================================================
//  Тесты: ASCII-форматтер таблиц
//
//  Проверяют ширину UTF-8, обрезку длинных значений, выравнивание чисел
//  вправо и строк влево, а также вывод NULL.
// ============================================================================

#include "framework.hpp"

#include "minidb/common/value.hpp"
#include "minidb/exec/table_printer.hpp"

#include <string>
#include <vector>

using minidb::Value;
using minidb::format::display_width;
using minidb::format::format_table;
using minidb::format::truncate_display;

/// Кириллица считается по одному знакоместу.
MINIDB_TEST(table_printer, utf8_width) {
    CHECK_EQ(display_width("abc"), std::size_t{3});
    CHECK_EQ(display_width("Анна"), std::size_t{4});
    CHECK_EQ(display_width(""), std::size_t{0});
}

/// Длинное значение обрезается с многоточием.
MINIDB_TEST(table_printer, truncate) {
    CHECK_EQ(truncate_display("abcdef", 4), std::string{"abc…"});
    CHECK_EQ(truncate_display("abc", 4), std::string{"abc"});
    CHECK_EQ(truncate_display("abcdef", 0), std::string{});
}

/// Числа выравниваются вправо, строки — влево.
MINIDB_TEST(table_printer, alignment) {
    const std::string table = format_table(
        {"id", "name"}, {{Value::make_int(1), Value::make_varchar("Анна")}});

    CHECK(table.find("| id | name |") != std::string::npos);
    CHECK(table.find("|  1 | Анна |") != std::string::npos);
}

/// NULL печатается словом NULL.
MINIDB_TEST(table_printer, null_value) {
    const std::string table = format_table({"name"}, {{Value::null()}});
    CHECK(table.find("NULL") != std::string::npos);
}

/// Длинные значения не ломают рамку.
MINIDB_TEST(table_printer, truncates_long_values) {
    const std::string table = format_table(
        {"text"}, {{Value::make_varchar(std::string(80, 'x'))}}, 10);
    CHECK(table.find("xxxxxxxxx…") != std::string::npos);
    CHECK(table.find(std::string(80, 'x')) == std::string::npos);
}

/// Пустой результат печатает заголовок и рамку.
MINIDB_TEST(table_printer, empty_rows) {
    const std::string table = format_table({"id"}, {});
    CHECK(table.find("| id |") != std::string::npos);
    CHECK(table.find("+----+") != std::string::npos);
}
