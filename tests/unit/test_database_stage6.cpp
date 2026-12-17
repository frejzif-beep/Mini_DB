// ============================================================================
//  Тесты: Database, этап 6 (агрегация и JOIN)
//
//  Проверяют INNER JOIN, LEFT JOIN с NULL-расширением и GROUP BY/HAVING.
// ============================================================================

#include "framework.hpp"
#include "test_utils.hpp"

#include "minidb/common/result.hpp"
#include "minidb/common/status.hpp"
#include "minidb/exec/database.hpp"
#include "minidb/exec/ddl_executor.hpp"
#include "minidb/exec/query_result.hpp"
#include "minidb/sql/parser.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>

using minidb::Database;
using minidb::StatusCode;
using minidb::exec::DdlResult;
using minidb::exec::InsertResult;
using minidb::exec::SelectResult;
using minidb::sql::Parser;

namespace {

/// Размер буферного пула для тестов.
constexpr std::size_t kTestPoolBytes = 8ull * 1024ull * 1024ull;

/// Разобрать и выполнить DDL.
minidb::Result<DdlResult> run_ddl(Database& db, std::string_view sql) {
    auto parsed = Parser::parse(sql);
    if (!parsed.ok()) {
        return parsed.status();
    }
    return db.execute_ddl(*parsed.value());
}

/// Разобрать и выполнить INSERT.
minidb::Result<InsertResult> run_insert(Database& db, std::string_view sql) {
    auto parsed = Parser::parse(sql);
    if (!parsed.ok()) {
        return parsed.status();
    }
    return db.execute_insert(static_cast<const minidb::sql::InsertStmt&>(*parsed.value()));
}

/// Разобрать и выполнить SELECT.
minidb::Result<SelectResult> run_select(Database& db, std::string_view sql) {
    auto parsed = Parser::parse(sql);
    if (!parsed.ok()) {
        return parsed.status();
    }
    return db.execute_select(static_cast<const minidb::sql::SelectStmt&>(*parsed.value()));
}

/// Открыть временную БД.
struct Fixture {
    minidb::test::TempFile file;
    std::unique_ptr<Database> db;

    explicit Fixture(std::string_view name) : file(std::string{name}) {
        auto opened = Database::open(file.path(), true, kTestPoolBytes);
        CHECK_TRUE(opened.ok());
        db = std::move(opened).value();
    }
};

/// Создать dept/emp и заполнить их.
void setup_company(Fixture& fixture) {
    CHECK_TRUE(run_ddl(*fixture.db, "CREATE TABLE dept (id INT PRIMARY KEY, name VARCHAR(20));").ok());
    CHECK_TRUE(run_ddl(*fixture.db,
                       "CREATE TABLE emp (id INT PRIMARY KEY, name VARCHAR(20), "
                       "dept_id INT, salary INT);")
                   .ok());
    CHECK_TRUE(run_insert(*fixture.db,
                          "INSERT INTO dept (id, name) VALUES (1, 'IT'), (2, 'Sales'), "
                          "(3, 'HR');")
                   .ok());
    CHECK_TRUE(run_insert(*fixture.db,
                          "INSERT INTO emp (id, name, dept_id, salary) VALUES "
                          "(1, 'Анна', 1, 100), (2, 'Борис', 1, 200), "
                          "(3, 'Вера', 2, 150), (4, 'Глеб', 2, NULL), "
                          "(5, 'Дина', 9, 300);")
                   .ok());
}

}  // namespace

/// INNER JOIN по равенству колонок.
MINIDB_TEST(database_stage6, inner_join) {
    Fixture fixture("minidb_stage6_inner.mdb");
    setup_company(fixture);

    auto selected = run_select(*fixture.db,
                               "SELECT e.name, d.name FROM emp e JOIN dept d "
                               "ON e.dept_id = d.id ORDER BY e.id;");
    CHECK_TRUE(selected.ok());
    CHECK_EQ(selected.value().headers.size(), std::size_t{2});
    CHECK_EQ(selected.value().rows.size(), std::size_t{4});
    CHECK_EQ(selected.value().rows[0][0].as_varchar(), std::string{"Анна"});
    CHECK_EQ(selected.value().rows[0][1].as_varchar(), std::string{"IT"});
    CHECK_EQ(selected.value().rows[3][0].as_varchar(), std::string{"Глеб"});
    CHECK_EQ(selected.value().rows[3][1].as_varchar(), std::string{"Sales"});
}

/// LEFT JOIN добавляет NULL для строк без пары.
MINIDB_TEST(database_stage6, left_join) {
    Fixture fixture("minidb_stage6_left.mdb");
    setup_company(fixture);

    auto selected = run_select(*fixture.db,
                               "SELECT d.name, e.name FROM dept d LEFT JOIN emp e "
                               "ON d.id = e.dept_id ORDER BY d.id, e.id;");
    CHECK_TRUE(selected.ok());
    CHECK_EQ(selected.value().rows.size(), std::size_t{5});
    CHECK_EQ(selected.value().rows[4][0].as_varchar(), std::string{"HR"});
    CHECK_TRUE(selected.value().rows[4][1].is_null());
}

/// GROUP BY, HAVING и ORDER BY по агрегату через алиас.
MINIDB_TEST(database_stage6, group_by_having) {
    Fixture fixture("minidb_stage6_group.mdb");
    setup_company(fixture);

    auto selected = run_select(*fixture.db,
                               "SELECT d.name, COUNT(*) AS cnt, SUM(e.salary) AS total "
                               "FROM emp e JOIN dept d ON e.dept_id = d.id "
                               "GROUP BY d.name HAVING COUNT(*) >= 2 "
                               "ORDER BY total DESC;");
    CHECK_TRUE(selected.ok());
    CHECK_EQ(selected.value().rows.size(), std::size_t{2});
    CHECK_EQ(selected.value().headers[1], std::string{"cnt"});
    CHECK_EQ(selected.value().headers[2], std::string{"total"});
    CHECK_EQ(selected.value().rows[0][0].as_varchar(), std::string{"IT"});
    CHECK_EQ(selected.value().rows[0][1].as_bigint(), std::int64_t{2});
    CHECK_EQ(selected.value().rows[0][2].as_bigint(), std::int64_t{300});
    CHECK_EQ(selected.value().rows[1][0].as_varchar(), std::string{"Sales"});
    CHECK_EQ(selected.value().rows[1][2].as_bigint(), std::int64_t{150});
}
