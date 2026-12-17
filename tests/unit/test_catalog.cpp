// ============================================================================
//  Тесты: каталог таблиц
//
//  Проверяют создание и поиск таблицы.
// ============================================================================

#include "framework.hpp"

#include "minidb/catalog/catalog.hpp"
#include "minidb/catalog/column.hpp"
#include "minidb/catalog/schema.hpp"
#include "minidb/common/status.hpp"

#include <string>
#include <string_view>
#include <utility>
#include <vector>

using minidb::Catalog;
using minidb::Column;
using minidb::Schema;
using minidb::StatusCode;
using minidb::TypeId;

namespace {

/// Схема с одной колонкой INT PRIMARY KEY.
Schema simple_schema() {
    Column id;
    id.name = "id";
    id.type = TypeId::Int;
    id.primary_key = true;
    id.not_null = true;
    return Schema({std::move(id)});
}

}  // namespace

/// Создание и поиск таблицы.
MINIDB_TEST(catalog, create_and_find) {
    Catalog catalog;
    CHECK_TRUE(catalog.create_table("users", simple_schema()).ok());
    CHECK_TRUE(catalog.table_exists("users"));
    CHECK_EQ(catalog.table_count(), std::size_t{1});

    auto table = catalog.find_table("users");
    CHECK_TRUE(table.ok());
    CHECK_EQ(table.value()->name, std::string{"users"});
    CHECK_EQ(table.value()->schema.size(), std::size_t{1});
}
