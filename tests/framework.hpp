// ============================================================================
//  MiniDB — микро-фреймворк тестов
//
//  Регистрация тестов макросом MINIDB_TEST, проверки CHECK/CHECK_EQ/CHECK_NE,
//  раннер с фильтром по имени, отчёт "[ RUN ] / [ OK ] / [ FAILED ]"
//  и итоговой строкой. Внешние зависимости не нужны.
// ============================================================================

#pragma once

#include <chrono>
#include <exception>
#include <format>
#include <iostream>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace minidb::test {

/// Исключение проваленной проверки.
class Failure : public std::exception {
public:
    /// Сохранить текст ошибки проверки.
    explicit Failure(std::string message) : message_(std::move(message)) {}

    /// Текст ошибки для отчёта.
    [[nodiscard]] const char* what() const noexcept override { return message_.c_str(); }

private:
    std::string message_;
};

/// Провалить текущий тест с сообщением и местом в файле.
[[noreturn]] inline void fail(std::string message, const char* file, int line) {
    throw Failure(std::format("{}:{}: {}", file, line, message));
}

/// Собрать сообщение для CHECK_EQ/CHECK_NE: выражения и оба значения.
template <typename Actual, typename Expected>
std::string describe_binary(const char* op,
                            const char* actual_expr,
                            const char* expected_expr,
                            const Actual& actual,
                            const Expected& expected) {
    std::ostringstream os;
    os << "проверка " << op << "(" << actual_expr << ", " << expected_expr << ") провалилась\n"
       << "фактически: " << actual << "\n"
       << "ожидалось : " << expected;
    return os.str();
}

/// Один зарегистрированный тест.
struct TestCase {
    std::string_view suite;
    std::string_view name;
    void (*fn)();

    /// Полное имя теста "группа.имя" для отчёта и фильтра.
    [[nodiscard]] std::string full_name() const {
        return std::string(suite) + "." + std::string(name);
    }
};

/// Реестр тестов и раннер.
class Registry {
public:
    /// Единственный реестр на процесс.
    static Registry& instance() {
        static Registry registry;
        return registry;
    }

    /// Добавить тест (вызывается регистратором при старте).
    void add(TestCase test_case) { tests_.push_back(test_case); }

    /// Все зарегистрированные тесты.
    [[nodiscard]] const std::vector<TestCase>& tests() const noexcept { return tests_; }

    /// Запустить тесты. Аргументы: `--list`, `--filter=подстрока`.
    /// Возвращает 0, если провалов нет, иначе 1.
    int run_all(int argc, char** argv) {
        std::string filter;
        bool list_only = false;

        for (int i = 1; i < argc; ++i) {
            const std::string_view arg = argv[i];
            if (arg == "--list") {
                list_only = true;
            } else if (arg.starts_with("--filter=")) {
                filter = std::string(arg.substr(std::string_view{"--filter="}.size()));
            } else {
                std::cerr << "неизвестный аргумент тестового раннера: " << arg << '\n';
                return 2;
            }
        }

        int passed = 0;
        int failed = 0;
        int skipped = 0;
        const auto start = std::chrono::steady_clock::now();

        for (const TestCase& test_case : tests_) {
            const std::string name = test_case.full_name();
            if (!filter.empty() && name.find(filter) == std::string::npos) {
                ++skipped;
                continue;
            }
            if (list_only) {
                std::cout << name << '\n';
                continue;
            }

            std::cout << "[ RUN      ] " << name << '\n';
            const auto test_start = std::chrono::steady_clock::now();
            try {
                test_case.fn();
                const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                                         std::chrono::steady_clock::now() - test_start)
                                         .count();
                std::cout << "[       OK ] " << name << " (" << elapsed << " ms)\n";
                ++passed;
            } catch (const Failure& failure) {
                std::cout << "[  FAILED  ] " << name << '\n' << "    " << failure.what() << '\n';
                ++failed;
            } catch (const std::exception& error) {
                std::cout << "[  FAILED  ] " << name
                          << "\n    необработанное исключение: " << error.what() << '\n';
                ++failed;
            } catch (...) {
                std::cout << "[  FAILED  ] " << name
                          << "\n    необработанное исключение неизвестного типа\n";
                ++failed;
            }
        }

        if (list_only) {
            return 0;
        }

        const auto total_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                                  std::chrono::steady_clock::now() - start)
                                  .count();

        std::cout << "\nИтого: " << passed << " пройдено, " << failed << " провалено";
        if (skipped > 0) {
            std::cout << ", " << skipped << " пропущено";
        }
        std::cout << " (" << total_ms << " ms)\n";

        return failed == 0 ? 0 : 1;
    }

private:
    Registry() = default;

    std::vector<TestCase> tests_;
};

/// Регистратор теста (срабатывает при статической инициализации).
struct Registrar {
    /// Добавить тест в реестр при загрузке программы.
    Registrar(std::string_view suite, std::string_view name, void (*fn)()) {
        Registry::instance().add(TestCase{suite, name, fn});
    }
};

}  // namespace minidb::test

/// Объявить и зарегистрировать тест: MINIDB_TEST(группа, имя) { ... }.
#define MINIDB_TEST(suite_name, test_name)                                              \
    static void minidb_test_##suite_name##_##test_name();                               \
    namespace {                                                                         \
    const ::minidb::test::Registrar minidb_test_registrar_##suite_name##_##test_name{   \
        #suite_name, #test_name, &minidb_test_##suite_name##_##test_name};              \
    }                                                                                   \
    static void minidb_test_##suite_name##_##test_name()

/// Проверить условие; при провале — сообщение и номер строки.
#define CHECK(condition)                                                                \
    do {                                                                                \
        if (!(condition)) {                                                             \
            ::minidb::test::fail(std::format("CHECK({}) провалилась", #condition),      \
                                 __FILE__, __LINE__);                                   \
        }                                                                               \
    } while (false)

/// Проверить равенство двух значений; при провале показать оба.
#define CHECK_EQ(actual, expected)                                                      \
    do {                                                                                \
        const auto minidb_actual = (actual);                                            \
        const auto minidb_expected = (expected);                                        \
        if (!(minidb_actual == minidb_expected)) {                                      \
            ::minidb::test::fail(                                                       \
                ::minidb::test::describe_binary("CHECK_EQ", #actual, #expected,         \
                                                minidb_actual, minidb_expected),        \
                __FILE__, __LINE__);                                                    \
        }                                                                               \
    } while (false)

/// Проверить неравенство двух значений; при провале показать оба.
#define CHECK_NE(actual, expected)                                                      \
    do {                                                                                \
        const auto minidb_actual = (actual);                                            \
        const auto minidb_expected = (expected);                                        \
        if (!(minidb_actual != minidb_expected)) {                                      \
            ::minidb::test::fail(                                                       \
                ::minidb::test::describe_binary("CHECK_NE", #actual, #expected,         \
                                                minidb_actual, minidb_expected),        \
                __FILE__, __LINE__);                                                    \
        }                                                                               \
    } while (false)

/// Проверить, что условие истинно.
#define CHECK_TRUE(condition) CHECK(condition)

/// Проверить, что условие ложно.
#define CHECK_FALSE(condition) CHECK(!(condition))
