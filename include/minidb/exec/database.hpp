// MiniDB — база данных (движок + файл)
//
//  Собирает вместе DiskManager, BufferPoolManager, каталог и TableHeap.
//  Открывает/создаёт файл *.mdb, загружает каталог из системных страниц,
//  выполняет DDL, INSERT и SELECT (seq scan, COUNT), сохраняет изменения.

#pragma once

#include "minidb/catalog/catalog.hpp"
#include "minidb/common/result.hpp"
#include "minidb/exec/ddl_executor.hpp"
#include "minidb/exec/query_result.hpp"
#include "minidb/sql/ast.hpp"
#include "minidb/storage/buffer_pool.hpp"
#include "minidb/storage/disk_manager.hpp"
#include "minidb/storage/table_heap.hpp"
#include "minidb/txn/lock_manager.hpp"
#include "minidb/txn/transaction_manager.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>

namespace minidb {

class WriteAheadLog;

/// Открытая база данных MiniDB.
class Database {
public:
    /// Открыть существующую БД или создать новую.
    ///
    /// `buffer_pool_bytes` — желаемый размер кэша; 0 означает 64 МБ.
    [[nodiscard]] static Result<std::unique_ptr<Database>> open(const std::string& path,
                                                                bool create_new,
                                                                std::size_t buffer_pool_bytes);

    /// Сохранить каталог, сбросить страницы и закрыть файл.
    ~Database();

    Database(const Database&) = delete;
    Database& operator=(const Database&) = delete;

    /// Каталог таблиц.
    [[nodiscard]] Catalog& catalog() noexcept { return catalog_; }

    /// Каталог только для чтения.
    [[nodiscard]] const Catalog& catalog() const noexcept { return catalog_; }

    /// Выполнить DDL и сразу сохранить каталог.
    [[nodiscard]] Result<exec::DdlResult> execute_ddl(const sql::Statement& statement);

    /// Выполнить INSERT; строки предварительно проверяются и кодируются.
    [[nodiscard]] Result<exec::InsertResult> execute_insert(const sql::InsertStmt& statement);

    /// Выполнить SELECT (WHERE, ORDER BY, LIMIT/OFFSET, DISTINCT, COUNT).
    [[nodiscard]] Result<exec::SelectResult> execute_select(const sql::SelectStmt& statement);

    /// Выполнить UPDATE с необязательным WHERE.
    [[nodiscard]] Result<exec::UpdateResult> execute_update(const sql::UpdateStmt& statement);

    /// Выполнить DELETE с необязательным WHERE.
    [[nodiscard]] Result<exec::DeleteResult> execute_delete(const sql::DeleteStmt& statement);

    /// Построить упрощённый план выполнения для EXPLAIN.
    [[nodiscard]] Result<std::string> explain(const sql::Statement& statement);

    /// Начать транзакцию (BEGIN).
    [[nodiscard]] Status begin_transaction();

    /// Зафиксировать транзакцию (COMMIT).
    [[nodiscard]] Status commit_transaction();

    /// Откатить транзакцию (ROLLBACK).
    [[nodiscard]] Status rollback_transaction();

    /// Сбросить страницы и очистить журнал (CHECKPOINT).
    [[nodiscard]] Status checkpoint();

    /// Задать таймаут ожидания блокировки.
    void set_lock_timeout(std::chrono::milliseconds timeout);

    /// Снимок статистики менеджера блокировок.
    [[nodiscard]] LockStats lock_stats() const;

    /// Есть ли активная транзакция.
    [[nodiscard]] bool transaction_active() const noexcept { return txn_.active(); }

    /// Владеет ли текущий поток активной транзакцией.
    [[nodiscard]] bool is_transaction_owner() const noexcept;

    /// Состояние транзакции.
    [[nodiscard]] TransactionState transaction_state() const noexcept { return txn_.state(); }

    /// Число живых строк таблицы.
    [[nodiscard]] Result<std::uint64_t> row_count(std::string_view table) const;

    /// Статистика БД и последнего запроса.
    [[nodiscard]] exec::DatabaseStats stats() const;

    /// Сохранить каталог в системные страницы.
    [[nodiscard]] Status save_catalog();

    /// Сбросить каталог, страницы и заголовок на диск.
    [[nodiscard]] Status flush();

    /// Путь к файлу БД.
    [[nodiscard]] const std::string& path() const noexcept { return disk_->path(); }

    /// Число страниц в файле.
    [[nodiscard]] std::uint32_t page_count() const noexcept { return disk_->page_count(); }

    /// Размер буферного пула в страницах.
    [[nodiscard]] std::size_t buffer_pool_pages() const noexcept {
        return buffer_pool_->pool_size();
    }

private:
    /// Создать объект вокруг уже открытого файла.
    Database(std::unique_ptr<DiskManager> disk, std::size_t buffer_pool_bytes);

    /// Загрузить каталог и привязать heap'ы к таблицам.
    [[nodiscard]] Status initialize_catalog();

    /// Прочитать сериализованный каталог из цепочки страниц.
    [[nodiscard]] Status load_catalog();

    /// Найти heap таблицы.
    [[nodiscard]] Result<TableHeap*> table_heap(std::string_view name);

    /// Найти heap таблицы только для чтения.
    [[nodiscard]] const TableHeap* find_heap(std::string_view name) const;

    /// Проверить и закодировать одну строку INSERT.
    [[nodiscard]] Result<std::vector<std::uint8_t>> prepare_row(
        const Schema& schema, const std::vector<std::size_t>& targets,
        const std::vector<sql::ExprPtr>& expressions) const;

    /// Проверить уникальные индексы строки (можно игнорировать один RID).
    [[nodiscard]] Status check_unique_indexes(const TableInfo& table,
                                              const std::vector<Value>& row,
                                              const RID* ignore_rid = nullptr);

    /// Добавить строку во все индексы таблицы.
    [[nodiscard]] Status insert_into_indexes(const TableInfo& table,
                                             const std::vector<Value>& row, RID rid);

    /// Удалить строку из всех индексов таблицы.
    [[nodiscard]] Status remove_from_indexes(const TableInfo& table,
                                             const std::vector<Value>& row, RID rid);

    /// Сохранить в каталоге новые корни индексов после split.
    [[nodiscard]] Status sync_index_roots(const TableInfo& table);

    /// Привести значения строки к типам схемы и проверить ограничения.
    [[nodiscard]] Result<std::vector<Value>> validate_row(const Schema& schema,
                                                          std::vector<Value> values) const;

    /// Запомнить параметры последнего запроса для `.stats`.
    void record_query(double seconds, std::uint32_t pages_read, std::uint64_t rows,
                      std::string plan);

    /// Восстановить БД по журналу WAL при открытии.
    [[nodiscard]] Status recover_from_wal();

    /// Сбросить страницы и заголовок на диск без сохранения каталога.
    [[nodiscard]] Status flush_pages();

    /// Путь к файлу журнала WAL.
    [[nodiscard]] std::string wal_path() const;

    /// Владелец блокировок текущей операции (0 — автозафиксация).
    [[nodiscard]] std::uint32_t lock_holder() const noexcept;

    /// Имена таблиц, которые затрагивает инструкция.
    [[nodiscard]] std::vector<std::string> statement_tables(
        const sql::Statement& statement) const;

    /// Нужна ли инструкции монопольная блокировка.
    [[nodiscard]] static bool statement_writes(sql::StatementKind kind) noexcept;

    /// Стабильный id ресурса блокировки для таблицы.
    [[nodiscard]] std::uint32_t lock_id_for(std::string_view table);

    /// Захватить блокировки таблиц инструкции (до выполнения).
    [[nodiscard]] Status acquire_statement_locks(const sql::Statement& statement,
                                                 std::uint32_t holder);

    std::unique_ptr<DiskManager> disk_;
    std::unique_ptr<BufferPoolManager> buffer_pool_;
    std::unique_ptr<WriteAheadLog> wal_;
    Catalog catalog_;
    std::unordered_map<std::string, std::unique_ptr<TableHeap>> heaps_;
    bool catalog_dirty_ = false;
    TransactionManager txn_;
    LockManager lock_manager_;
    mutable std::recursive_mutex engine_mutex_;
    mutable std::mutex lock_registry_mutex_;
    std::unordered_map<std::string, std::uint32_t> table_lock_ids_;
    std::uint32_t next_lock_id_ = 1;
    std::thread::id txn_owner_;
    double last_query_seconds_ = 0.0;
    std::uint32_t last_pages_read_ = 0;
    std::uint64_t last_rows_ = 0;
    std::string last_plan_;
};

}  // namespace minidb
