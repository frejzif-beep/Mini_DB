// ============================================================================
//  MiniDB — точка входа CLI
//
//  Разбирает аргументы командной строки (--help, --version, --create,
//  -c/-f, --log-level, --buffer-pool-size), проверяет их сочетания
//  и возвращает коды 0/1/2/3. Работа с файлом БД появится на этапе 3.
// ============================================================================

#include "minidb/common/logging.hpp"
#include "minidb/common/result.hpp"
#include "minidb/common/status.hpp"
#include "minidb/version.hpp"

#include <charconv>
#include <cstddef>
#include <format>
#include <iostream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace {

/// Коды возврата процесса (см. раздел 14 плана).
enum class ExitCode : int {
    Ok = 0,
    SqlError = 1,
    DbError = 2,
    UsageError = 3,
};

struct Options {
    std::string db_path;
    std::string log_level = "info";
    std::string command;
    std::string script;
    std::size_t buffer_pool_mb = 64;
    bool show_help = false;
    bool show_version = false;
    bool create_db = false;
    bool color = true;
};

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
           "  -l, --log-level <уровень>  error | warn | info | debug (по умолчанию info)\n"
           "      --buffer-pool-size <МБ>  размер буферного кэша (по умолчанию 64)\n"
           "      --no-color           отключить цветной вывод\n\n"
           "Примеры:\n"
           "  minidb --version\n"
           "  minidb data/shop.mdb\n"
           "  minidb data/new.mdb --create\n"
           "  minidb data/shop.mdb -c \"SELECT COUNT(*) FROM users\"\n";
}

void print_version(std::ostream& out) {
    out << minidb::kProjectName << ' ' << minidb::version_string() << " (" << minidb::kBuildType
        << ", " << minidb::compiler_name() << ' ' << minidb::compiler_version_string() << ", "
        << minidb::cpp_standard_string() << ")\n";
}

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

minidb::Result<Options> parse_args(int argc, char** argv) {
    Options options;
    bool db_path_set = false;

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

        if (arg == "-l" || arg == "--log-level") {
            auto value = require_value(i, arg);
            if (!value.ok()) {
                return value.status();
            }
            options.log_level = std::move(value).value();
            continue;
        }
        if (arg.starts_with("--log-level=")) {
            options.log_level = std::string(arg.substr(std::string_view{"--log-level="}.size()));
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
    if ((!options.command.empty() || !options.script.empty()) && options.db_path.empty()) {
        return minidb::Status::error(minidb::StatusCode::InvalidArgument,
                                     "для -c/-f требуется путь к файлу БД");
    }

    return options;
}

}  // namespace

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

    const auto level = minidb::log::parse_level(options.log_level);
    if (!level.has_value()) {
        std::cerr << "ОШИБКА E-ARG-01: неизвестный уровень логирования \"" << options.log_level
                  << "\". Допустимо: error, warn, info, debug.\n";
        return static_cast<int>(ExitCode::UsageError);
    }
    minidb::log::set_level(*level);

    minidb::log::debug("файл БД: {}", options.db_path);
    minidb::log::debug("буферный пул: {} МБ", options.buffer_pool_mb);
    minidb::log::debug("цветной вывод: {}", options.color ? "да" : "нет");

    std::cout << minidb::kProjectName << ' ' << minidb::version_string() << " · "
              << (options.create_db ? "создание БД" : "открытие БД") << ": " << options.db_path
              << '\n';
    std::cerr << "Движок MiniDB ещё не реализован: этап 0 завершён, работа с файлом БД "
                 "появится на этапе 3.\n";
    return static_cast<int>(ExitCode::DbError);
}
