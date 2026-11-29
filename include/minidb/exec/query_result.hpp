// MiniDB — результаты выполнения запросов
//
//  Небольшие структуры, которые исполнитель возвращает REPL: сколько строк
//  вставлено, набор заголовков и строк для SELECT, готовая строка-итог.

#pragma once

#include "minidb/common/value.hpp"

#include <cstddef>
#include <string>
#include <vector>

namespace minidb::exec {

/// Итог INSERT.
struct InsertResult {
    std::size_t rows_inserted = 0;
    std::string summary;
};

/// Итог SELECT.
struct SelectResult {
    std::vector<std::string> headers;
    std::vector<std::vector<Value>> rows;
    std::string summary;
};

}  // namespace minidb::exec
