// ============================================================================
//  Тесты: Database, этап 4
//
//  Сквозные сценарии WHERE, ORDER BY, LIMIT/OFFSET, DISTINCT, LIKE, IN,
//  BETWEEN, IS NULL, UPDATE и DELETE, перезапуск после изменений, EXPLAIN,
//  статистика `.stats` и переиспользование страниц после DROP TABLE.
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
using minidb::exec::DeleteResult;
using minidb::exec::InsertResult;
using minidb::exec::SelectResult;
using minidb::exec::UpdateResult;
using minidb::sql::Parser;

namespace {

/// Размер буферного пула для тестов.
constexpr std::size_t kTestPoolBytes = 4ull * 1024ull * 1024ull;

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

/// Разобрать и выполнить UPDATE.
minidb::Result<UpdateResult> run_update(Database& db, std::string_view sql) {
    auto parsed = Parser::parse(sql);
    if (!parsed.ok()) {
        return parsed.status();
    }
    return db.execute_update(static_cast<const minidb::sql::UpdateStmt&>(*parsed.value()));
}

/// Разобрать и выполнить DELETE.
minidb::Result<DeleteResult> run_delete(Database& db, std::string_view sql) {
    auto parsed = Parser::parse(sql);
    if (!parsed.ok()) {
        return parsed.status();
    }
    return db.execute_delete(static_cast<const minidb::sql::DeleteStmt&>(*parsed.value()));
}

/// Разобрать и построить план EXPLAIN.
minidb::Result<std::string> run_explain(Database& db, std::string_view sql) {
    auto parsed = Parser::parse(sql);
    if (!parsed.ok()) {
        return parsed.status();
    }
    return db.explain(*parsed.value());
}

/// Создать таблицу `users` и заполнить её пятью строками.
void setup_users(Database& db) {
    CHECK_TRUE(run_ddl(db, "CREATE TABLE users (id INT PRIMARY KEY, name VARCHAR(20), "
                           "age INT, city VARCHAR(20));")
                   .ok());
    CHECK_TRUE(run_insert(db, "INSERT INTO users VALUES "
                              "(1, 'Alice', 30, 'Moscow'), "
                              "(2, 'Bob', 17, 'Kazan'), "
                              "(3, 'Carol', 25, 'Moscow'), "
                              "(4, 'Dave', NULL, 'Omsk'), "
                              "(5, 'Eve', 40, 'Kazan');")
                   .ok());
}

/// Открыть временную БД и заполнить её.
struct Fixture {
    minidb::test::TempFile file{"minidb_db_stage4.mdb"};
    std::unique_ptr<Database> db;

    explicit Fixture(std::string_view name) : file(std::string{name}) {
        auto opened = Database::open(file.path(), true, kTestPoolBytes);
        CHECK_TRUE(opened.ok());
        db = std::move(opened).value();
    }
};

}  // namespace

/// WHERE + ORDER BY DESC + LIMIT.
MINIDB_TEST(database_stage4, where_order_by_limit) {
    Fixture fixture("minidb_stage4_where.mdb");
    setup_users(*fixture.db);

    auto selected = run_select(*fixture.db, "SELECT name FROM users WHERE age >= 25 "
                                            "ORDER BY age DESC LIMIT 2;");
    CHECK_TRUE(selected.ok());
    CHECK_EQ(selected.value().rows.size(), std::size_t{2});
    CHECK_EQ(selected.value().rows[0][0].as_varchar(), std::string{"Eve"});
    CHECK_EQ(selected.value().rows[1][0].as_varchar(), std::string{"Alice"});
}

/// ORDER BY по двум колонкам.
MINIDB_TEST(database_stage4, order_by_multiple_columns) {
    Fixture fixture("minidb_stage4_order.mdb");
    setup_users(*fixture.db);

    auto selected = run_select(*fixture.db, "SELECT name FROM users ORDER BY city ASC, age DESC;");
    CHECK_TRUE(selected.ok());
    CHECK_EQ(selected.value().rows.size(), std::size_t{5});
    CHECK_EQ(selected.value().rows[0][0].as_varchar(), std::string{"Eve"});
    CHECK_EQ(selected.value().rows[1][0].as_varchar(), std::string{"Bob"});
    CHECK_EQ(selected.value().rows[2][0].as_varchar(), std::string{"Alice"});
    CHECK_EQ(selected.value().rows[3][0].as_varchar(), std::string{"Carol"});
    CHECK_EQ(selected.value().rows[4][0].as_varchar(), std::string{"Dave"});
}

/// LIMIT и OFFSET.
MINIDB_TEST(database_stage4, limit_and_offset) {
    Fixture fixture("minidb_stage4_offset.mdb");
    setup_users(*fixture.db);

    auto selected = run_select(*fixture.db, "SELECT id FROM users ORDER BY id LIMIT 2 OFFSET 1;");
    CHECK_TRUE(selected.ok());
    CHECK_EQ(selected.value().rows.size(), std::size_t{2});
    CHECK_EQ(selected.value().rows[0][0].as_int(), std::int32_t{2});
    CHECK_EQ(selected.value().rows[1][0].as_int(), std::int32_t{3});
}

/// DISTINCT.
MINIDB_TEST(database_stage4, distinct) {
    Fixture fixture("minidb_stage4_distinct.mdb");
    setup_users(*fixture.db);

    auto selected = run_select(*fixture.db, "SELECT DISTINCT city FROM users ORDER BY city;");
    CHECK_TRUE(selected.ok());
    CHECK_EQ(selected.value().rows.size(), std::size_t{3});
    CHECK_EQ(selected.value().rows[0][0].as_varchar(), std::string{"Kazan"});
    CHECK_EQ(selected.value().rows[1][0].as_varchar(), std::string{"Moscow"});
    CHECK_EQ(selected.value().rows[2][0].as_varchar(), std::string{"Omsk"});
}

/// LIKE, IN и BETWEEN в WHERE.
MINIDB_TEST(database_stage4, where_operators) {
    Fixture fixture("minidb_stage4_where_ops.mdb");
    setup_users(*fixture.db);

    auto like = run_select(*fixture.db, "SELECT name FROM users WHERE name LIKE '%e' "
                                        "ORDER BY name;");
    CHECK_TRUE(like.ok());
    CHECK_EQ(like.value().rows.size(), std::size_t{3});
    CHECK_EQ(like.value().rows[0][0].as_varchar(), std::string{"Alice"});
    CHECK_EQ(like.value().rows[1][0].as_varchar(), std::string{"Dave"});
    CHECK_EQ(like.value().rows[2][0].as_varchar(), std::string{"Eve"});

    auto in = run_select(*fixture.db, "SELECT name FROM users WHERE id IN (2, 4, 9) ORDER BY id;");
    CHECK_TRUE(in.ok());
    CHECK_EQ(in.value().rows.size(), std::size_t{2});
    CHECK_EQ(in.value().rows[0][0].as_varchar(), std::string{"Bob"});
    CHECK_EQ(in.value().rows[1][0].as_varchar(), std::string{"Dave"});

    auto between = run_select(*fixture.db, "SELECT name FROM users "
                                           "WHERE age BETWEEN 18 AND 30 ORDER BY id;");
    CHECK_TRUE(between.ok());
    CHECK_EQ(between.value().rows.size(), std::size_t{2});
    CHECK_EQ(between.value().rows[0][0].as_varchar(), std::string{"Alice"});
    CHECK_EQ(between.value().rows[1][0].as_varchar(), std::string{"Carol"});
}

/// WHERE age IS NULL.
MINIDB_TEST(database_stage4, where_is_null) {
    Fixture fixture("minidb_stage4_null.mdb");
    setup_users(*fixture.db);

    auto selected = run_select(*fixture.db, "SELECT name FROM users WHERE age IS NULL;");
    CHECK_TRUE(selected.ok());
    CHECK_EQ(selected.value().rows.size(), std::size_t{1});
    CHECK_EQ(selected.value().rows[0][0].as_varchar(), std::string{"Dave"});
}

/// UPDATE с WHERE, арифметикой и функцией.
MINIDB_TEST(database_stage4, update_with_where) {
    Fixture fixture("minidb_stage4_update.mdb");
    setup_users(*fixture.db);

    auto bob = run_update(*fixture.db, "UPDATE users SET age = 18 WHERE name = 'Bob';");
    CHECK_TRUE(bob.ok());
    CHECK_EQ(bob.value().rows_updated, std::size_t{1});

    auto bob_age = run_select(*fixture.db, "SELECT age FROM users WHERE id = 2;");
    CHECK_TRUE(bob_age.ok());
    CHECK_EQ(bob_age.value().rows[0][0].as_int(), std::int32_t{18});

    auto alice = run_update(*fixture.db, "UPDATE users SET age = age + 1 WHERE id = 1;");
    CHECK_TRUE(alice.ok());
    CHECK_EQ(alice.value().rows_updated, std::size_t{1});

    auto alice_age = run_select(*fixture.db, "SELECT age FROM users WHERE id = 1;");
    CHECK_TRUE(alice_age.ok());
    CHECK_EQ(alice_age.value().rows[0][0].as_int(), std::int32_t{31});

    auto carol = run_update(*fixture.db, "UPDATE users SET name = UPPER(name) WHERE id = 3;");
    CHECK_TRUE(carol.ok());
    auto carol_name = run_select(*fixture.db, "SELECT name FROM users WHERE id = 3;");
    CHECK_TRUE(carol_name.ok());
    CHECK_EQ(carol_name.value().rows[0][0].as_varchar(), std::string{"CAROL"});
}

/// UPDATE без WHERE меняет все строки.
MINIDB_TEST(database_stage4, update_without_where) {
    Fixture fixture("minidb_stage4_update_all.mdb");
    setup_users(*fixture.db);

    auto updated = run_update(*fixture.db, "UPDATE users SET city = 'X';");
    CHECK_TRUE(updated.ok());
    CHECK_EQ(updated.value().rows_updated, std::size_t{5});

    auto selected = run_select(*fixture.db, "SELECT COUNT(*) FROM users WHERE city = 'X';");
    CHECK_TRUE(selected.ok());
    CHECK_EQ(selected.value().rows[0][0].as_bigint(), std::int64_t{5});
}

/// DELETE с WHERE, без совпадений и всей таблицы.
MINIDB_TEST(database_stage4, delete_rows) {
    Fixture fixture("minidb_stage4_delete.mdb");
    setup_users(*fixture.db);

    auto bob = run_delete(*fixture.db, "DELETE FROM users WHERE age < 20;");
    CHECK_TRUE(bob.ok());
    CHECK_EQ(bob.value().rows_deleted, std::size_t{1});

    auto count_after = run_select(*fixture.db, "SELECT COUNT(*) FROM users;");
    CHECK_TRUE(count_after.ok());
    CHECK_EQ(count_after.value().rows[0][0].as_bigint(), std::int64_t{4});

    auto missing = run_delete(*fixture.db, "DELETE FROM users WHERE id = 999;");
    CHECK_TRUE(missing.ok());
    CHECK_EQ(missing.value().rows_deleted, std::size_t{0});

    auto all = run_delete(*fixture.db, "DELETE FROM users;");
    CHECK_TRUE(all.ok());
    CHECK_EQ(all.value().rows_deleted, std::size_t{4});
}

/// UPDATE и DELETE сохраняются после перезапуска.
MINIDB_TEST(database_stage4, update_delete_persist) {
    minidb::test::TempFile file("minidb_stage4_persist.mdb");
    {
        auto opened = Database::open(file.path(), true, kTestPoolBytes);
        CHECK_TRUE(opened.ok());
        Database& db = *opened.value();
        setup_users(db);
        CHECK_TRUE(run_update(db, "UPDATE users SET age = 99 WHERE id = 1;").ok());
        CHECK_TRUE(run_delete(db, "DELETE FROM users WHERE id = 2;").ok());
        CHECK_TRUE(db.flush().ok());
    }

    auto reopened = Database::open(file.path(), false, kTestPoolBytes);
    CHECK_TRUE(reopened.ok());
    Database& db = *reopened.value();

    auto alice = run_select(db, "SELECT age FROM users WHERE id = 1;");
    CHECK_TRUE(alice.ok());
    CHECK_EQ(alice.value().rows[0][0].as_int(), std::int32_t{99});

    auto count = run_select(db, "SELECT COUNT(*) FROM users;");
    CHECK_TRUE(count.ok());
    CHECK_EQ(count.value().rows[0][0].as_bigint(), std::int64_t{4});

    auto bob = run_select(db, "SELECT * FROM users WHERE id = 2;");
    CHECK_TRUE(bob.ok());
    CHECK_EQ(bob.value().rows.size(), std::size_t{0});
}

/// EXPLAIN показывает шаги конвейера.
MINIDB_TEST(database_stage4, explain_plan) {
    Fixture fixture("minidb_stage4_explain.mdb");
    setup_users(*fixture.db);

    auto select = run_explain(*fixture.db, "EXPLAIN SELECT name FROM users "
                                           "WHERE age > 20 ORDER BY age DESC LIMIT 2;");
    CHECK_TRUE(select.ok());
    CHECK(select.value().find("SeqScan users") != std::string::npos);
    CHECK(select.value().find("Filter") != std::string::npos);
    CHECK(select.value().find("Sort") != std::string::npos);
    CHECK(select.value().find("Limit") != std::string::npos);
    CHECK(select.value().find("Project") != std::string::npos);

    auto update = run_explain(*fixture.db, "EXPLAIN UPDATE users SET age = 1 WHERE id = 1;");
    CHECK_TRUE(update.ok());
    CHECK(update.value().find("Update users") != std::string::npos);

    auto remove = run_explain(*fixture.db, "EXPLAIN DELETE FROM users WHERE id = 1;");
    CHECK_TRUE(remove.ok());
    CHECK(remove.value().find("Delete users") != std::string::npos);
}

/// Статистика `.stats` и число строк.
MINIDB_TEST(database_stage4, stats_and_row_count) {
    Fixture fixture("minidb_stage4_stats.mdb");
    setup_users(*fixture.db);

    auto selected = run_select(*fixture.db, "SELECT * FROM users;");
    CHECK_TRUE(selected.ok());

    const auto stats = fixture.db->stats();
    CHECK(stats.page_count > 0);
    CHECK_EQ(stats.last_rows, std::uint64_t{5});
    CHECK_FALSE(stats.last_plan.empty());

    auto count = fixture.db->row_count("users");
    CHECK_TRUE(count.ok());
    CHECK_EQ(count.value(), std::uint64_t{5});
}

/// DROP TABLE освобождает страницы, а новая таблица их переиспользует.
MINIDB_TEST(database_stage4, drop_reuses_pages) {
    Fixture fixture("minidb_stage4_free.mdb");

    CHECK_TRUE(run_ddl(*fixture.db, "CREATE TABLE big (id INT PRIMARY KEY, "
                                    "payload VARCHAR(60));")
                   .ok());

    std::string insert = "INSERT INTO big VALUES ";
    for (int i = 0; i < 200; ++i) {
        if (i > 0) {
            insert += ", ";
        }
        insert += "(" + std::to_string(i) + ", 'payload-payload-payload-payload-payload-payload-"
                  + std::to_string(i) + "')";
    }
    insert += ";";
    CHECK_TRUE(run_insert(*fixture.db, insert).ok());

    const std::uint32_t pages_before = fixture.db->page_count();
    CHECK(pages_before > 1);

    CHECK_TRUE(run_ddl(*fixture.db, "DROP TABLE big;").ok());
    CHECK_EQ(fixture.db->page_count(), pages_before);

    CHECK_TRUE(run_ddl(*fixture.db, "CREATE TABLE small (id INT PRIMARY KEY);").ok());
    CHECK_EQ(fixture.db->page_count(), pages_before);
}
