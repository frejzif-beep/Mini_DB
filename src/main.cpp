//  MiniDB — точка входа
//
//  Разбирает аргументы командной строки (--help, --create, --port,
//  --buffer-pool-size), открывает файл БД и запускает веб-интерфейс.
//  Возвращает коды 0/2/3.

#include "minidb/common/result.hpp"
#include "minidb/common/status.hpp"
#include "minidb/server/web_server.hpp"

#include <charconv>
#include <cstddef>
#include <cstdint>
#include <format>
#include <iostream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace {

/// Коды возврата процесса.
enum class ExitCode : int {
    Ok = 0,
    DbError = 2,
    UsageError = 3,
};

/// Разобранные аргументы командной строки.
struct Options {
    std::string db_path;
    std::size_t buffer_pool_mb = 64;
    bool show_help = false;
    bool create_db = false;
    std::uint16_t port = 8080;
};

/// Напечатать справку по использованию.
void print_usage(std::ostream& out) {
    out << "MiniDB — мини-СУБД на C++20 (веб-интерфейс)\n\n"
           "Использование:\n"
           "  minidb <файл-БД> [флаги]\n\n"
           "Флаги:\n"
           "  -h, --help               показать эту справку\n"
           "      --create             создать новый файл БД\n"
           "      --buffer-pool-size <МБ>  размер буферного кэша (по умолчанию 64)\n"
           "      --port <номер>       порт веб-интерфейса (по умолчанию 8080)\n\n"
           "Примеры:\n"
           "  minidb data/shop.mdb\n"
           "  minidb data/new.mdb --create\n"
           "  minidb data/shop.mdb --port 9000\n";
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

    // Взять значение следующего аргумента (для флагов вида "--port 8080").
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
        if (arg == "--create") {
            options.create_db = true;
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

    // --help важнее остальных проверок.
    if (options.show_help) {
        return options;
    }

    if (options.create_db && options.db_path.empty()) {
        return minidb::Status::error(minidb::StatusCode::InvalidArgument,
                                     "--create требует путь к файлу БД");
    }

    return options;
}

}  // namespace

/// Точка входа: разобрать аргументы и запустить веб-интерфейс.
int main(int argc, char** argv) {
    const auto parsed = parse_args(argc, argv);
    if (!parsed.ok()) {
        std::cerr << "ОШИБКА " << parsed.status().to_string() << "\n\n";
        print_usage(std::cerr);
        return static_cast<int>(ExitCode::UsageError);
    }

    const Options& options = parsed.value();

    if (options.show_help || options.db_path.empty()) {
        print_usage(std::cout);
        return static_cast<int>(ExitCode::Ok);
    }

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
