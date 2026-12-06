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

/// Итог UPDATE.
struct UpdateResult {
    std::size_t rows_updated = 0;
    std::string summary;
};

/// Итог DELETE.
struct DeleteResult {
    std::size_t rows_deleted = 0;
    std::string summary;
};

/// Итог SELECT.
struct SelectResult {
    std::vector<std::string> headers;
    std::vector<std::vector<Value>> rows;
    std::string summary;
};

/// Статистика БД и последнего запроса для `.stats`.
struct DatabaseStats {
    std::uint32_t page_count = 0;
    std::size_t pool_size = 0;
    std::size_t pages_in_cache = 0;
    std::size_t dirty_pages = 0;
    std::uint64_t hits = 0;
    std::uint64_t misses = 0;
    std::uint64_t lock_granted = 0;
    std::uint64_t lock_waits = 0;
    std::uint64_t lock_timeouts = 0;
    std::uint64_t lock_deadlocks = 0;
    double last_query_seconds = 0.0;
    std::uint32_t last_pages_read = 0;
    std::uint64_t last_rows = 0;
    std::string last_plan;
};

}  // namespace minidb::exec
