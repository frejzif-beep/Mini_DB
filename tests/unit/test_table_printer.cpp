// ============================================================================
//  Тесты: ASCII-форматтер таблиц
//
//  Проверяют выравнивание чисел вправо и строк влево, а также вывод NULL.
// ============================================================================

#include "framework.hpp"

#include "minidb/common/value.hpp"
#include "minidb/exec/table_printer.hpp"

#include <string>
#include <vector>

using minidb::Value;
using minidb::format::format_table;

/// Числа выравниваются вправо, строки — влево.
MINIDB_TEST(table_printer, alignment) {
    const std::string table =
        format_table({"id", "name"}, {{Value::make_int(1), Value::make_varchar("Анна")}});

    CHECK(table.find("| id | name |") != std::string::npos);
    CHECK(table.find("|  1 | Анна |") != std::string::npos);
}

/// NULL печатается словом NULL.
MINIDB_TEST(table_printer, null_value) {
    const std::string table = format_table({"name"}, {{Value::null()}});
    CHECK(table.find("NULL") != std::string::npos);
}
