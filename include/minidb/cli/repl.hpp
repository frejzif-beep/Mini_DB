// MiniDB — интерактивная консоль (REPL)
//
//  Читает ввод построчно, продолжает набор до `;`, выполняет мета-команды
//  (.help, .quit, .history, .read, .tables, .schema) и передаёт SQL
//  в Database: DDL, INSERT и SELECT работают с реальным файлом БД.

#pragma once

#include "minidb/common/status.hpp"
#include "minidb/exec/database.hpp"

#include <cstddef>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace minidb::cli {

/// Параметры запуска REPL.
struct ReplOptions {
    std::string db_path;                ///< путь к файлу БД
    bool color = true;                  ///< цветной вывод OK/ОШИБКА
    bool create = false;                ///< режим --create
    bool interactive = true;            ///< печатать приглашение и баннер
    std::size_t buffer_pool_mb = 64;    ///< размер буферного пула в МБ
};

/// Консоль MiniDB: ввод, мета-команды, разбор SQL и вывод результата.
class Repl {
public:
    /// Создать REPL с указанными параметрами.
    explicit Repl(ReplOptions options);

    /// Открыть файл БД. Вызывается до run()/execute_one().
    [[nodiscard]] Status open_database();

    /// Открыта ли база.
    [[nodiscard]] bool database_open() const noexcept { return database_ != nullptr; }

    /// Запустить интерактивный цикл. Возвращает код возврата процесса.
    int run();

    /// Выполнить одну SQL-инструкцию (режим `-c`). true — успех.
    bool execute_one(std::string_view sql);

    /// Выполнить несколько инструкций из текста. true — все успешны.
    bool execute_script_text(std::string_view text);

    /// Выполнить SQL-файл. 0 — успех, 1 — ошибка SQL, 2 — ошибка файла.
    int run_script_file(const std::string& path);

private:
    /// Напечатать баннер при старте интерактивной сессии.
    void print_banner() const;

    /// Обработать мета-команду; false — команда требует выхода.
    bool handle_meta_command(std::string_view command);

    /// Напечатать справку по мета-командам.
    void print_help() const;

    /// Напечатать историю запросов сессии.
    void print_history() const;

    /// Напечатать список таблиц (.tables).
    void print_tables() const;

    /// Напечатать список индексов (.indexes).
    void print_indexes() const;

    /// Напечатать схему одной таблицы или всех (.schema).
    void print_schema(std::string_view table) const;

    /// Напечатать статистику БД и последнего запроса (.stats).
    void print_stats() const;

    /// Выполнить одну инструкцию и напечатать итог.
    bool execute_statement_text(std::string_view statement);

    /// Напечатать сообщение об ошибке (с цветом, если включён).
    void print_error(const Status& status) const;

    /// Напечатать успешный итог с временем выполнения.
    void print_ok(std::string_view summary, double seconds) const;

    ReplOptions options_;
    std::vector<std::string> history_;
    std::unique_ptr<Database> database_;
    bool explain_on_ = false;
};

}  // namespace minidb::cli
