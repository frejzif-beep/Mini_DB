// ============================================================================
//  Тесты: приёмочный сценарий этапа 3
//
//  Вставляет 100 000 строк через Database, закрывает файл, открывает снова
//  и проверяет, что COUNT(*) по-прежнему равен 100 000. Это повторяет
//  критерий приёмки этапа: «вставка 100 000 строк, перезапуск, все на месте».
// ============================================================================

#include "framework.hpp"
#include "test_utils.hpp"

#include "minidb/common/status.hpp"
#include "minidb/common/value.hpp"
#include "minidb/exec/database.hpp"
#include "minidb/exec/ddl_executor.hpp"
#include "minidb/exec/query_result.hpp"
#include "minidb/sql/ast.hpp"
#include "minidb/sql/parser.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

using minidb::Database;
using minidb::Value;
using minidb::exec::DdlResult;
using minidb::exec::SelectResult;
using minidb::sql::Parser;

namespace {

/// Размер пула для приёмочного теста.
constexpr std::size_t kStressPoolBytes = 32ull * 1024ull * 1024ull;

/// Количество строк в приёмочном тесте.
constexpr int kStressRows = 100'000;

/// Выполнить DDL.
minidb::Result<DdlResult> stress_ddl(Database& db, std::string_view sql) {
    auto parsed = Parser::parse(sql);
    if (!parsed.ok()) {
        return parsed.status();
    }
    return db.execute_ddl(*parsed.value());
}

/// Выполнить SELECT.
minidb::Result<SelectResult> stress_select(Database& db, std::string_view sql) {
    auto parsed = Parser::parse(sql);
    if (!parsed.ok()) {
        return parsed.status();
    }
    return db.execute_select(static_cast<const minidb::sql::SelectStmt&>(*parsed.value()));
}

}  // namespace

/// 100 000 строк сохраняются после перезапуска.
MINIDB_TEST(storage_stress, insert_100k_and_reopen) {
    minidb::test::TempFile file("minidb_stage3_100k.mdb");

    {
        auto opened = Database::open(file.path(), true, kStressPoolBytes);
        CHECK_TRUE(opened.ok());
        Database& db = *opened.value();

        CHECK_TRUE(stress_ddl(db, "CREATE TABLE bulk (id INT PRIMARY KEY, name VARCHAR(10));").ok());

        minidb::sql::InsertStmt insert;
        insert.table = "bulk";
        insert.rows.reserve(kStressRows);
        for (int i = 0; i < kStressRows; ++i) {
            std::vector<minidb::sql::ExprPtr> row;
            row.push_back(std::make_unique<minidb::sql::LiteralExpr>(
                Value::make_int(i), minidb::sql::Position{}));
            row.push_back(std::make_unique<minidb::sql::LiteralExpr>(
                Value::make_varchar("x"), minidb::sql::Position{}));
            insert.rows.push_back(std::move(row));
        }

        auto inserted = db.execute_insert(insert);
        CHECK_TRUE(inserted.ok());
        CHECK_EQ(inserted.value().rows_inserted, static_cast<std::size_t>(kStressRows));

        auto counted = stress_select(db, "SELECT COUNT(*) FROM bulk;");
        CHECK_TRUE(counted.ok());
        CHECK_EQ(counted.value().rows[0][0].as_bigint(), static_cast<std::int64_t>(kStressRows));
    }

    {
        auto opened = Database::open(file.path(), false, kStressPoolBytes);
        CHECK_TRUE(opened.ok());
        Database& db = *opened.value();

        auto counted = stress_select(db, "SELECT COUNT(*) FROM bulk;");
        CHECK_TRUE(counted.ok());
        CHECK_EQ(counted.value().rows[0][0].as_bigint(), static_cast<std::int64_t>(kStressRows));
    }
}
