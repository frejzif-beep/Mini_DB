//  MiniDB — точка входа CLI
//
//  Разбирает аргументы командной строки (--help, --version, --create,
//  -c/-f, --buffer-pool-size), проверяет их сочетания,
//  открывает файл БД через REPL и возвращает коды 0/1/2/3.

#include "minidb/cli/repl.hpp"
#include "minidb/common/result.hpp"
#include "minidb/common/status.hpp"
#include "minidb/server/web_server.hpp"
#include "minidb/version.hpp"

#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <format>
#include <iostream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

#if defined(_WIN32)
#include <io.h>
#else
#include <unistd.h>
#endif

namespace {

/// Коды возврата процесса.
enum class ExitCode : int {
    Ok = 0,
    SqlError = 1,
    DbError = 2,
    UsageError = 3,
};

/// Разобранные аргументы командной строки.
struct Options {
    std::string db_path;
    std::string command;
    std::string script;
    std::size_t buffer_pool_mb = 64;
    bool show_help = false;
    bool show_version = false;
    bool create_db = false;
    bool color = true;
    bool serve = false;
    std::uint16_t port = 8080;
};

/// Напечатать справку по использованию.
void print_usage(std::ostream& out) {
    out << "MiniDB — мини-СУБД на C++20\n\n"
           "Использование:\n"
           "  minidb [флаги] [файл-БД]\n\n"
           "Флаги:\n"
           "  -h, --help               показать эту справку\n"
           "  -v, --version            показать версию и параметры сборки\n"
           "      --create             создать новый файл БД\n"
           "  -c, --command <SQL>      выполнить один SQL-запрос и выйти\n"
           "  -f, --file <путь>        выполнить SQL-скрипт и выйти\n"
           "      --buffer-pool-size <МБ>  размер буферного кэша (по умолчанию 64)\n"
           "      --no-color           отключить цветной вывод\n"
           "      --serve              запустить веб-интерфейс (http://127.0.0.1)\n"
           "      --port <номер>       порт веб-интерфейса (по умолчанию 8080)\n\n"
           "Примеры:\n"
           "  minidb --version\n"
           "  minidb data/shop.mdb\n"
           "  minidb data/new.mdb --create\n"
           "  minidb data/shop.mdb -c \"SELECT COUNT(*) FROM users\"\n";
}

/// Напечатать версию, тип сборки и сведения о компиляторе.
void print_version(std::ostream& out) {
    out << minidb::kProjectName << ' ' << minidb::version_string() << " (" << minidb::kBuildType
        << ", " << minidb::compiler_name() << ' ' << minidb::compiler_version_string() << ", "
        << minidb::cpp_standard_string() << ")\n";
}

/// Проверить, является ли стандартный ввод терминалом (нужно для приглашения REPL).
bool stdin_is_tty() {
#if defined(_WIN32)
    return _isatty(_fileno(stdin)) != 0;
#else
    return isatty(STDIN_FILENO) != 0;
#endif
}

/// Разобрать положительное целое (например, размер буферного пула).
minidb::Result<std::size_t> parse_positive_size(std::string_view text, std::string_view flag) {
    std::size_t value = 0;
    const char* begin = text.data();
    const char* end = text.data() + text.size();
    const auto result = std::from_chars(begin, end, value);

    if (result.ec != std::errc{} || result.ptr != end || value == 0) {
        return minidb::Status::error(
            minidb::StatusCode::InvalidArgument,
            std::format("{}: ожидалось положительное целое число, получено \"{}\"", flag, text));
    }
    return value;
}

/// Разобрать все аргументы; при ошибке вернуть Status с пояснением.
minidb::Result<Options> parse_args(int argc, char** argv) {
    Options options;
    bool db_path_set = false;

    // Взять значение следующего аргумента (для флагов вида "-c SQL").
    auto require_value = [&](int& index, std::string_view flag) -> minidb::Result<std::string> {
        if (index + 1 >= argc) {
            return minidb::Status::error(minidb::StatusCode::InvalidArgument,
                                         std::format("флаг {} требует значения", flag));
        }
        ++index;
        return std::string(argv[index]);
    };

    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];

        if (arg == "-h" || arg == "--help") {
            options.show_help = true;
            continue;
        }
        if (arg == "-v" || arg == "--version") {
            options.show_version = true;
            continue;
        }
        if (arg == "--create") {
            options.create_db = true;
            continue;
        }
        if (arg == "--no-color") {
            options.color = false;
            continue;
        }
        if (arg == "--serve") {
            options.serve = true;
            continue;
        }
        if (arg == "--port") {
            auto value = require_value(i, arg);
            if (!value.ok()) {
                return value.status();
            }
            auto parsed = parse_positive_size(value.value(), arg);
            if (!parsed.ok()) {
                return parsed.status();
            }
            if (parsed.value() > 65535) {
                return minidb::Status::error(minidb::StatusCode::InvalidArgument,
                                             "--port: номер порта больше 65535");
            }
            options.port = static_cast<std::uint16_t>(parsed.value());
            continue;
        }
        if (arg.starts_with("--port=")) {
            const auto text = arg.substr(std::string_view{"--port="}.size());
            auto parsed = parse_positive_size(text, "--port");
            if (!parsed.ok()) {
                return parsed.status();
            }
            if (parsed.value() > 65535) {
                return minidb::Status::error(minidb::StatusCode::InvalidArgument,
                                             "--port: номер порта больше 65535");
            }
            options.port = static_cast<std::uint16_t>(parsed.value());
            continue;
        }

        if (arg == "-c" || arg == "--command") {
            auto value = require_value(i, arg);
            if (!value.ok()) {
                return value.status();
            }
            options.command = std::move(value).value();
            continue;
        }
        if (arg.starts_with("--command=")) {
            options.command = std::string(arg.substr(std::string_view{"--command="}.size()));
            continue;
        }

        if (arg == "-f" || arg == "--file") {
            auto value = require_value(i, arg);
            if (!value.ok()) {
                return value.status();
            }
            options.script = std::move(value).value();
            continue;
        }
        if (arg.starts_with("--file=")) {
            options.script = std::string(arg.substr(std::string_view{"--file="}.size()));
            continue;
        }

        if (arg == "--buffer-pool-size") {
            auto value = require_value(i, arg);
            if (!value.ok()) {
                return value.status();
            }
            auto parsed = parse_positive_size(value.value(), arg);
            if (!parsed.ok()) {
                return parsed.status();
            }
            options.buffer_pool_mb = parsed.value();
            continue;
        }
        if (arg.starts_with("--buffer-pool-size=")) {
            const auto text = arg.substr(std::string_view{"--buffer-pool-size="}.size());
            auto parsed = parse_positive_size(text, "--buffer-pool-size");
            if (!parsed.ok()) {
                return parsed.status();
            }
            options.buffer_pool_mb = parsed.value();
            continue;
        }

        if (arg.starts_with('-')) {
            return minidb::Status::error(minidb::StatusCode::InvalidArgument,
                                         std::format("неизвестный флаг: {}", arg));
        }

        if (db_path_set) {
            return minidb::Status::error(
                minidb::StatusCode::InvalidArgument,
                std::format("указано больше одного файла БД: \"{}\"", arg));
        }
        options.db_path = std::string(arg);
        db_path_set = true;
    }

    // --help/--version важнее остальных проверок.
    if (options.show_help || options.show_version) {
        return options;
    }

    if (!options.command.empty() && !options.script.empty()) {
        return minidb::Status::error(minidb::StatusCode::InvalidArgument,
                                     "нельзя одновременно использовать -c и -f");
    }
    if (options.create_db && options.db_path.empty()) {
        return minidb::Status::error(minidb::StatusCode::InvalidArgument,
                                     "--create требует путь к файлу БД");
    }
    if (options.serve && options.db_path.empty()) {
        return minidb::Status::error(minidb::StatusCode::InvalidArgument,
                                     "--serve требует путь к файлу БД");
    }
    if ((!options.command.empty() || !options.script.empty()) && options.db_path.empty()) {
        return minidb::Status::error(minidb::StatusCode::InvalidArgument,
                                     "для -c/-f требуется путь к файлу БД");
    }

    return options;
}

}  // namespace

/// Точка входа: разобрать аргументы и выполнить режим.
int main(int argc, char** argv) {
    const auto parsed = parse_args(argc, argv);
    if (!parsed.ok()) {
        std::cerr << "ОШИБКА " << parsed.status().to_string() << "\n\n";
        print_usage(std::cerr);
        return static_cast<int>(ExitCode::UsageError);
    }

    const Options& options = parsed.value();

    if (options.show_version) {
        print_version(std::cout);
        return static_cast<int>(ExitCode::Ok);
    }

    if (options.show_help || options.db_path.empty()) {
        print_usage(std::cout);
        return static_cast<int>(ExitCode::Ok);
    }

    if (options.serve) {
        minidb::server::WebServerOptions server_options;
        server_options.db_path = options.db_path;
        server_options.create = options.create_db;
        server_options.buffer_pool_mb = options.buffer_pool_mb;
        server_options.port = options.port;

        minidb::server::WebServer server(std::move(server_options));
        const minidb::Status opened = server.open_database();
        if (!opened.ok()) {
            std::cerr << "ОШИБКА " << opened.to_string() << '\n';
            return static_cast<int>(ExitCode::DbError);
        }
        return server.run();
    }

    minidb::cli::ReplOptions repl_options;
    repl_options.db_path = options.db_path;
    repl_options.color = options.color;
    repl_options.create = options.create_db;
    repl_options.interactive = stdin_is_tty();
    repl_options.buffer_pool_mb = options.buffer_pool_mb;

    minidb::cli::Repl repl(std::move(repl_options));

    const minidb::Status opened = repl.open_database();
    if (!opened.ok()) {
        std::cerr << "ОШИБКА " << opened.to_string() << '\n';
        return static_cast<int>(ExitCode::DbError);
    }

    if (!options.command.empty()) {
        return repl.execute_one(options.command) ? static_cast<int>(ExitCode::Ok)
                                                 : static_cast<int>(ExitCode::SqlError);
    }
    if (!options.script.empty()) {
        return repl.run_script_file(options.script);
    }
    return repl.run();
}
