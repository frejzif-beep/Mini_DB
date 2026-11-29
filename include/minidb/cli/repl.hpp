// MiniDB — интерактивная консоль (REPL)
//
//  Читает ввод построчно, продолжает набор до `;`, выполняет мета-команды
//  (.help, .quit, .history, .read) и передаёт SQL в парсер. На этапе 1
//  запросы только разбираются: каталог, хранение и исполнение — следующие этапы.

#pragma once

#include "minidb/catalog/catalog.hpp"
#include "minidb/common/status.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace minidb::cli {

/// Параметры запуска REPL.
struct ReplOptions {
    std::string db_path;        ///< путь к файлу БД (пока не используется)
    bool color = true;          ///< цветной вывод OK/ОШИБКА
    bool create = false;        ///< режим --create
    bool interactive = true;    ///< печатать приглашение и баннер
};

/// Консоль MiniDB: ввод, мета-команды, разбор SQL и вывод результата.
class Repl {
public:
    /// Создать REPL с указанными параметрами.
    explicit Repl(ReplOptions options);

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

    /// Напечатать схему одной таблицы или всех (.schema).
    void print_schema(std::string_view table) const;

    /// Выполнить одну инструкцию и напечатать итог.
    bool execute_statement_text(std::string_view statement);

    /// Напечатать сообщение об ошибке (с цветом, если включён).
    void print_error(const Status& status) const;

    /// Напечатать успешный итог с временем выполнения.
    void print_ok(std::string_view summary, double seconds) const;

    ReplOptions options_;
    std::vector<std::string> history_;
    Catalog catalog_;
};

}  // namespace minidb::cli
