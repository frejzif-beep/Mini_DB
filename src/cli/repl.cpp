// MiniDB — реализация консольного REPL
//
//  Многострочный ввод до `;`, мета-команды (.help/.quit/.history/.read/
//  .tables/.schema), разбор SQL парсером и выполнение через Database.
//  SELECT печатается ASCII-таблицей, остальные запросы — строкой OK/ОШИБКА.

#include "minidb/cli/repl.hpp"

#include "minidb/common/string_utils.hpp"
#include "minidb/exec/table_printer.hpp"
#include "minidb/sql/ast.hpp"
#include "minidb/sql/parser.hpp"
#include "minidb/version.hpp"

#include <chrono>
#include <csignal>
#include <format>
#include <fstream>
#include <iostream>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace minidb::cli {
namespace {

/// Флаг прерывания по Ctrl+C (обработчик сигнала не должен делать ничего сложного).
volatile std::sig_atomic_t g_interrupted = 0;

/// Обработчик Ctrl+C: только выставить флаг.
void handle_sigint(int) {
    g_interrupted = 1;
}

/// Убрать пробелы по краям.
std::string trim_copy(std::string_view text) {
    std::size_t begin = 0;
    std::size_t end = text.size();
    while (begin < end && (text[begin] == ' ' || text[begin] == '\t' || text[begin] == '\r' ||
                           text[begin] == '\n')) {
        ++begin;
    }
    while (end > begin && (text[end - 1] == ' ' || text[end - 1] == '\t' ||
                           text[end - 1] == '\r' || text[end - 1] == '\n')) {
        --end;
    }
    return std::string{text.substr(begin, end - begin)};
}

/// Привести ASCII-строку к нижнему регистру.
std::string to_lower_ascii(std::string_view text) {
    std::string result;
    result.reserve(text.size());
    for (const char c : text) {
        result += (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
    }
    return result;
}

/// Заменить переводы строк и повторные пробелы одним пробелом (для истории).
std::string collapse_whitespace(std::string_view text) {
    std::string result;
    bool pending_space = false;
    for (const char c : text) {
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            pending_space = !result.empty();
            continue;
        }
        if (pending_space) {
            result += ' ';
            pending_space = false;
        }
        result += c;
    }
    return result;
}

/// Есть ли в тексте что-то кроме пробелов, комментариев и `;`.
bool has_sql_content(std::string_view text) {
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == ';') {
            continue;
        }
        if (c == '-' && i + 1 < text.size() && text[i + 1] == '-') {
            while (i < text.size() && text[i] != '\n') {
                ++i;
            }
            continue;
        }
        return true;
    }
    return false;
}

/// Найти конец первой инструкции (`;` вне строки и комментария).
std::optional<std::size_t> find_statement_end(std::string_view text) {
    bool in_string = false;
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (in_string) {
            if (c == '\'') {
                if (i + 1 < text.size() && text[i + 1] == '\'') {
                    ++i;
                } else {
                    in_string = false;
                }
            }
            continue;
        }
        if (c == '\'') {
            in_string = true;
            continue;
        }
        if (c == '-' && i + 1 < text.size() && text[i + 1] == '-') {
            while (i < text.size() && text[i] != '\n') {
                ++i;
            }
            continue;
        }
        if (c == ';') {
            return i + 1;
        }
    }
    return std::nullopt;
}

/// Разбить текст скрипта на инструкции по `;`.
std::vector<std::string> split_statements(std::string_view text) {
    std::vector<std::string> result;
    std::string_view rest = text;

    while (const auto end = find_statement_end(rest)) {
        std::string statement = trim_copy(rest.substr(0, *end));
        if (has_sql_content(statement)) {
            result.push_back(std::move(statement));
        }
        rest.remove_prefix(*end);
    }

    std::string tail = trim_copy(rest);
    if (has_sql_content(tail)) {
        result.push_back(std::move(tail));
    }
    return result;
}

}  // namespace

/// Создать REPL.
Repl::Repl(ReplOptions options) : options_(std::move(options)) {}

/// Открыть файл БД.
Status Repl::open_database() {
    if (options_.db_path.empty()) {
        return Status::error(StatusCode::InvalidArgument, "не указан путь к файлу БД");
    }

    auto opened = Database::open(options_.db_path, options_.create,
                                 options_.buffer_pool_mb * 1024 * 1024);
    if (!opened.ok()) {
        return opened.status();
    }
    database_ = std::move(opened).value();
    return Status::success();
}

/// Напечатать баннер сессии.
void Repl::print_banner() const {
    std::cout << kProjectName << ' ' << version_string() << " · storage engine · " << kBuildType
              << '\n';
    if (database_) {
        std::cout << "БД: " << database_->path() << " · страниц: " << database_->page_count()
                  << " · буферный пул: " << database_->buffer_pool_pages() << " стр.\n";
    } else {
        std::cout << "БД: " << options_.db_path << " · не открыта\n";
    }
    std::cout << "Подсказка: .help — команды, .quit — выход\n\n";
}

/// Справка по мета-командам.
void Repl::print_help() const {
    std::cout << "Мета-команды:\n"
                 "  .help              эта справка\n"
                 "  .history           история запросов сессии\n"
                 "  .read <файл>       выполнить SQL-скрипт\n"
                 "  .tables            список таблиц\n"
                 "  .indexes           список индексов\n"
                 "  .schema [таблица]  DDL таблицы (всех — без аргумента)\n"
                 "  .stats             статистика БД, кэша и последнего запроса\n"
                 "  .explain on|off    показывать план перед SELECT\n"
                 "  .quit | .exit      выход\n\n"
                 "SQL, который уже работает:\n"
                 "  CREATE TABLE ...;  DROP TABLE ...;  DESCRIBE ...;\n"
                 "  CREATE [UNIQUE] INDEX ... ON t (col);  DROP INDEX ...;\n"
                 "  INSERT INTO ... VALUES (...);\n"
                 "  SELECT ... FROM t [WHERE ...] [ORDER BY ...] [LIMIT ...];\n"
                 "  UPDATE t SET ... [WHERE ...];  DELETE FROM t [WHERE ...];\n"
                 "  SELECT COUNT(*) FROM t;  EXPLAIN SELECT ...;\n"
                 "GROUP BY и JOIN появятся на этапе 6.\n";
}

/// История запросов сессии.
void Repl::print_history() const {
    if (history_.empty()) {
        std::cout << "История пуста.\n";
        return;
    }
    std::cout << "История (" << history_.size() << "):\n";
    for (std::size_t i = 0; i < history_.size(); ++i) {
        std::cout << std::format("  {:>2}. {}\n", i + 1, history_[i]);
    }
}

/// Список таблиц каталога.
void Repl::print_tables() const {
    if (!database_) {
        std::cout << "База не открыта.\n";
        return;
    }

    const Catalog& catalog = database_->catalog();
    if (catalog.table_count() == 0) {
        std::cout << "Таблиц пока нет.\n";
        return;
    }

    std::cout << "Таблицы (" << catalog.table_count() << "):\n";
    for (const std::string& name : catalog.table_names()) {
        auto table = catalog.find_table(name);
        if (!table.ok()) {
            continue;
        }
        auto rows = database_->row_count(name);
        const std::string rows_text = rows.ok() ? std::to_string(rows.value()) : "?";
        std::cout << std::format("  {}  ·  колонок {}  ·  строк {}\n", table.value()->name,
                                 table.value()->schema.size(), rows_text);
    }
}

/// Список индексов каталога.
void Repl::print_indexes() const {
    if (!database_) {
        std::cout << "База не открыта.\n";
        return;
    }

    const Catalog& catalog = database_->catalog();
    std::size_t total = 0;
    for (const TableInfo& table : catalog.tables()) {
        total += table.indexes.size();
    }
    if (total == 0) {
        std::cout << "Индексов пока нет.\n";
        return;
    }

    std::cout << "Индексы (" << total << "):\n";
    for (const TableInfo& table : catalog.tables()) {
        for (const IndexInfo& index : table.indexes) {
            std::cout << std::format("  {}  ·  {}  ·  {}{}\n", index.name, table.name,
                                     index.column, index.unique ? "  ·  UNIQUE" : "");
        }
    }
}

/// Схема одной таблицы или всех таблиц.
void Repl::print_schema(std::string_view table) const {
    if (!database_) {
        std::cout << "База не открыта.\n";
        return;
    }

    const Catalog& catalog = database_->catalog();
    if (!table.empty()) {
        auto found = catalog.find_table(table);
        if (!found.ok()) {
            print_error(found.status());
            return;
        }
        std::cout << found.value()->schema.to_sql(found.value()->name);
        return;
    }

    if (catalog.table_count() == 0) {
        std::cout << "Таблиц пока нет.\n";
        return;
    }

    for (const std::string& name : catalog.table_names()) {
        auto found = catalog.find_table(name);
        if (found.ok()) {
            std::cout << found.value()->schema.to_sql(found.value()->name);
        }
    }
}

/// Статистика БД и последнего запроса.
void Repl::print_stats() const {
    if (!database_) {
        std::cout << "База не открыта.\n";
        return;
    }

    const exec::DatabaseStats stats = database_->stats();
    const std::uint64_t accesses = stats.hits + stats.misses;
    const double hit_rate =
        accesses == 0 ? 0.0 : 100.0 * static_cast<double>(stats.hits) / static_cast<double>(accesses);

    std::cout << std::format("БД:               {}  ({} страниц)\n", database_->path(),
                             stats.page_count);
    std::cout << std::format(
        "Буферный пул:     {} стр., в кэше {}, грязных {}, hit rate {:.1f}%\n", stats.pool_size,
        stats.pages_in_cache, stats.dirty_pages, hit_rate);
    std::cout << std::format(
        "Блокировки:       выдано {}, ожиданий {}, таймаутов {}, deadlock {}\n",
        stats.lock_granted, stats.lock_waits, stats.lock_timeouts, stats.lock_deadlocks);
    std::cout << std::format(
        "Последний запрос: {:.3f} c, страниц {}, строк {}\n", stats.last_query_seconds,
        stats.last_pages_read, stats.last_rows);
    if (!stats.last_plan.empty()) {
        std::cout << "План:             " << stats.last_plan << '\n';
    }
}

/// Сообщение об ошибке (красное, если цвет включён).
void Repl::print_error(const Status& status) const {
    const std::string text = status.to_string();
    if (options_.color) {
        std::cerr << "\033[31mОШИБКА\033[0m " << text;
    } else {
        std::cerr << "ОШИБКА " << text;
    }
    if (text.empty() || text.back() != '\n') {
        std::cerr << '\n';
    }
}

/// Успешный итог с временем выполнения.
void Repl::print_ok(std::string_view summary, double seconds) const {
    if (options_.color) {
        std::cout << "\033[32mOK\033[0m";
    } else {
        std::cout << "OK";
    }
    std::cout << "  " << summary << std::format("  ·  {:.3f} c\n", seconds);
}

/// Обработать мета-команду; false — выход.
bool Repl::handle_meta_command(std::string_view command) {
    const std::string trimmed = trim_copy(command);
    const std::size_t space = trimmed.find_first_of(" \t");
    const std::string word = to_lower_ascii(
        space == std::string::npos ? std::string_view{trimmed} : std::string_view{trimmed}.substr(0, space));
    const std::string argument =
        space == std::string::npos ? std::string{} : trim_copy(std::string_view{trimmed}.substr(space));

    if (word == ".quit" || word == ".exit" || word == ".q") {
        return false;
    }
    if (word == ".help" || word == ".h" || word == ".?") {
        print_help();
        return true;
    }
    if (word == ".history") {
        print_history();
        return true;
    }
    if (word == ".read") {
        if (argument.empty()) {
            print_error(Status::error(StatusCode::InvalidArgument, "использование: .read <файл>"));
            return true;
        }
        (void)run_script_file(argument);
        return true;
    }
    if (word == ".tables") {
        print_tables();
        return true;
    }
    if (word == ".indexes") {
        print_indexes();
        return true;
    }
    if (word == ".schema") {
        print_schema(argument);
        return true;
    }
    if (word == ".stats") {
        print_stats();
        return true;
    }
    if (word == ".explain") {
        if (argument.empty()) {
            std::cout << "Показ плана: " << (explain_on_ ? "включён" : "выключен") << '\n';
            return true;
        }
        if (iequals(argument, "on")) {
            explain_on_ = true;
            std::cout << "Показ плана: включён\n";
            return true;
        }
        if (iequals(argument, "off")) {
            explain_on_ = false;
            std::cout << "Показ плана: выключен\n";
            return true;
        }
        print_error(Status::error(StatusCode::InvalidArgument,
                                  "использование: .explain on|off"));
        return true;
    }

    print_error(Status::error(StatusCode::InvalidArgument,
                              std::format("неизвестная мета-команда \"{}\"", trimmed)));
    return true;
}

/// Выполнить одну инструкцию и напечатать итог.
bool Repl::execute_statement_text(std::string_view statement) {
    std::string sql = trim_copy(statement);
    if (!sql.empty() && sql.back() != ';') {
        sql += ';';
    }

    if (!database_) {
        print_error(Status::error(StatusCode::Internal, "база данных не открыта"));
        return false;
    }

    const auto start = std::chrono::steady_clock::now();
    auto parsed = sql::Parser::parse(sql);
    if (!parsed.ok()) {
        print_error(parsed.status());
        return false;
    }

    const sql::Statement& parsed_statement = *parsed.value();

    switch (parsed_statement.kind()) {
        case sql::StatementKind::CreateTable:
        case sql::StatementKind::DropTable:
        case sql::StatementKind::CreateIndex:
        case sql::StatementKind::DropIndex:
        case sql::StatementKind::DescribeTable: {
            auto result = database_->execute_ddl(parsed_statement);
            const double seconds =
                std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
            if (!result.ok()) {
                print_error(result.status());
                return false;
            }
            if (!result.value().output.empty()) {
                std::cout << result.value().output;
            }
            print_ok(result.value().summary, seconds);
            return true;
        }

        case sql::StatementKind::Insert: {
            const auto& insert = static_cast<const sql::InsertStmt&>(parsed_statement);
            auto result = database_->execute_insert(insert);
            const double seconds =
                std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
            if (!result.ok()) {
                print_error(result.status());
                return false;
            }
            print_ok(result.value().summary, seconds);
            return true;
        }

        case sql::StatementKind::Update: {
            const auto& update = static_cast<const sql::UpdateStmt&>(parsed_statement);
            auto result = database_->execute_update(update);
            const double seconds =
                std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
            if (!result.ok()) {
                print_error(result.status());
                return false;
            }
            print_ok(result.value().summary, seconds);
            return true;
        }

        case sql::StatementKind::Delete: {
            const auto& remove = static_cast<const sql::DeleteStmt&>(parsed_statement);
            auto result = database_->execute_delete(remove);
            const double seconds =
                std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
            if (!result.ok()) {
                print_error(result.status());
                return false;
            }
            print_ok(result.value().summary, seconds);
            return true;
        }

        case sql::StatementKind::Select: {
            const auto& select = static_cast<const sql::SelectStmt&>(parsed_statement);
            if (explain_on_) {
                auto plan = database_->explain(select);
                if (!plan.ok()) {
                    print_error(plan.status());
                    return false;
                }
                std::cout << plan.value();
            }
            auto result = database_->execute_select(select);
            const double seconds =
                std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
            if (!result.ok()) {
                print_error(result.status());
                return false;
            }
            std::cout << format::format_table(result.value().headers, result.value().rows);
            print_ok(result.value().summary, seconds);
            return true;
        }

        case sql::StatementKind::Explain: {
            const auto& explain = static_cast<const sql::ExplainStmt&>(parsed_statement);
            if (explain.statement == nullptr) {
                print_error(Status::error(StatusCode::Internal, "EXPLAIN без инструкции"));
                return false;
            }
            auto plan = database_->explain(*explain.statement);
            const double seconds =
                std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
            if (!plan.ok()) {
                print_error(plan.status());
                return false;
            }
            std::cout << plan.value();
            print_ok("EXPLAIN", seconds);
            return true;
        }

        case sql::StatementKind::Begin:
        case sql::StatementKind::Commit:
        case sql::StatementKind::Rollback: {
            const auto kind = parsed_statement.kind();
            const Status status = kind == sql::StatementKind::Begin
                                      ? database_->begin_transaction()
                                      : (kind == sql::StatementKind::Commit
                                             ? database_->commit_transaction()
                                             : database_->rollback_transaction());
            const double seconds =
                std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
            if (!status.ok()) {
                print_error(status);
                return false;
            }
            const char* label = kind == sql::StatementKind::Begin
                                    ? "BEGIN"
                                    : (kind == sql::StatementKind::Commit ? "COMMIT"
                                                                          : "ROLLBACK");
            print_ok(label, seconds);
            return true;
        }

        case sql::StatementKind::Checkpoint: {
            const Status status = database_->checkpoint();
            const double seconds =
                std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
            if (!status.ok()) {
                print_error(status);
                return false;
            }
            print_ok("CHECKPOINT", seconds);
            return true;
        }
    }

    print_error(Status::error(StatusCode::NotImplemented, "неизвестный вид инструкции"));
    return false;
}

/// Выполнить одну SQL-инструкцию (режим -c).
bool Repl::execute_one(std::string_view sql) {
    const std::string text = trim_copy(sql);
    if (text.empty()) {
        return true;
    }
    history_.push_back(collapse_whitespace(text));
    return execute_statement_text(text);
}

/// Выполнить текст из нескольких инструкций.
bool Repl::execute_script_text(std::string_view text) {
    bool success = true;
    for (const std::string& statement : split_statements(text)) {
        history_.push_back(collapse_whitespace(statement));
        if (!execute_statement_text(statement)) {
            success = false;
            break;
        }
    }
    return success;
}

/// Выполнить SQL-файл.
int Repl::run_script_file(const std::string& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        print_error(Status::error(StatusCode::FileNotFound,
                                  std::format("не удалось открыть файл \"{}\"", path)));
        return 2;
    }

    const std::string text{std::istreambuf_iterator<char>(file),
                           std::istreambuf_iterator<char>()};
    return execute_script_text(text) ? 0 : 1;
}

/// Интерактивный цикл REPL.
int Repl::run() {
    std::signal(SIGINT, handle_sigint);

    if (!database_) {
        print_error(Status::error(StatusCode::Internal, "база данных не открыта"));
        return 2;
    }

    if (options_.interactive) {
        print_banner();
    }

    std::string buffer;
    while (true) {
        if (options_.interactive) {
            std::cout << (buffer.empty() ? "minidb> " : "minidb-> ") << std::flush;
        }

        std::string line;
        if (!std::getline(std::cin, line)) {
            if (g_interrupted != 0) {
                g_interrupted = 0;
                std::cin.clear();
                buffer.clear();
                std::cout << "\n";
                continue;
            }
            break;  // конец ввода
        }

        if (g_interrupted != 0) {
            g_interrupted = 0;
            buffer.clear();
            std::cout << "\n";
            continue;
        }

        const std::string trimmed = trim_copy(line);
        if (buffer.empty() && !trimmed.empty() && trimmed.front() == '.') {
            if (!handle_meta_command(trimmed)) {
                return 0;
            }
            continue;
        }

        if (!buffer.empty()) {
            buffer += '\n';
        }
        buffer += line;

        while (const auto end = find_statement_end(buffer)) {
            std::string statement = trim_copy(std::string_view{buffer}.substr(0, *end));
            buffer.erase(0, *end);
            if (has_sql_content(statement)) {
                history_.push_back(collapse_whitespace(statement));
                execute_statement_text(statement);
            }
        }

        if (!has_sql_content(buffer)) {
            buffer.clear();
        }
    }

    // Выполнить незавершённый последний запрос (например, при вводе из файла без `;`).
    if (has_sql_content(buffer)) {
        history_.push_back(collapse_whitespace(buffer));
        execute_statement_text(buffer);
    }
    return 0;
}

}  // namespace minidb::cli
