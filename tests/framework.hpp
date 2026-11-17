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
    explicit Failure(std::string message) : message_(std::move(message)) {}

    [[nodiscard]] const char* what() const noexcept override { return message_.c_str(); }

private:
    std::string message_;
};

/// Провалить текущий тест с сообщением.
[[noreturn]] inline void fail(std::string message, const char* file, int line) {
    throw Failure(std::format("{}:{}: {}", file, line, message));
}

template <typename Actual, typename Expected>
std::string describe_binary(const char* op,
                            const char* actual_expr,
                            const char* expected_expr,
                            const Actual& actual,
                            const Expected& expected) {
    std::ostringstream os;
    os << "проверка " << op << "(" << actual_expr << ", " << expected_expr << ") провалилась\n"
       << "    фактически: " << actual << "\n"
       << "    ожидалось : " << expected;
    return os.str();
}

struct TestCase {
    std::string_view suite;
    std::string_view name;
    void (*fn)();

    [[nodiscard]] std::string full_name() const {
        return std::string(suite) + "." + std::string(name);
    }
};

/// Реестр тестов и раннер.
class Registry {
public:
    static Registry& instance() {
        static Registry registry;
        return registry;
    }

    void add(TestCase test_case) { tests_.push_back(test_case); }

    [[nodiscard]] const std::vector<TestCase>& tests() const noexcept { return tests_; }

    /// Аргументы: `--list`, `--filter=подстрока`.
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
    Registrar(std::string_view suite, std::string_view name, void (*fn)()) {
        Registry::instance().add(TestCase{suite, name, fn});
    }
};

}  // namespace minidb::test

#define MINIDB_TEST(suite_name, test_name)                                              \
    static void minidb_test_##suite_name##_##test_name();                               \
    namespace {                                                                         \
    const ::minidb::test::Registrar minidb_test_registrar_##suite_name##_##test_name{   \
        #suite_name, #test_name, &minidb_test_##suite_name##_##test_name};              \
    }                                                                                   \
    static void minidb_test_##suite_name##_##test_name()

#define CHECK(condition)                                                                \
    do {                                                                                \
        if (!(condition)) {                                                             \
            ::minidb::test::fail(std::format("CHECK({}) провалилась", #condition),      \
                                 __FILE__, __LINE__);                                   \
        }                                                                               \
    } while (false)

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

#define CHECK_TRUE(condition) CHECK(condition)
#define CHECK_FALSE(condition) CHECK(!(condition))
