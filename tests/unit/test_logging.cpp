// ============================================================================
//  Тесты: логирование
//
//  Проверяют разбор уровней и их имена, фильтрацию сообщений по уровню,
//  передачу сообщений в подменённый sink и смену текущего уровня.
// ============================================================================

#include "framework.hpp"

#include "minidb/common/logging.hpp"

#include <cstddef>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

/// Возвращает логгер в исходное состояние даже при провале проверки.
struct LoggingGuard {
    /// Сбросить sink и вернуть уровень Info после теста.
    ~LoggingGuard() {
        minidb::log::reset_sink();
        minidb::log::set_level(minidb::log::Level::Info);
    }
};

}  // namespace

/// Разбор уровней из текста, включая синонимы и регистр.
MINIDB_TEST(logging, parse_level) {
    using minidb::log::Level;
    using minidb::log::parse_level;

    CHECK_EQ(parse_level("debug").value(), Level::Debug);
    CHECK_EQ(parse_level("DEBUG").value(), Level::Debug);
    CHECK_EQ(parse_level("info").value(), Level::Info);
    CHECK_EQ(parse_level("warn").value(), Level::Warn);
    CHECK_EQ(parse_level("warning").value(), Level::Warn);
    CHECK_EQ(parse_level("error").value(), Level::Error);
    CHECK_EQ(parse_level("err").value(), Level::Error);

    CHECK_FALSE(parse_level("trace").has_value());
    CHECK_FALSE(parse_level("").has_value());
}

/// Текстовые имена уровней.
MINIDB_TEST(logging, level_names) {
    using minidb::log::Level;
    using minidb::log::level_name;

    CHECK_EQ(level_name(Level::Error), std::string_view{"ERROR"});
    CHECK_EQ(level_name(Level::Warn), std::string_view{"WARN"});
    CHECK_EQ(level_name(Level::Info), std::string_view{"INFO"});
    CHECK_EQ(level_name(Level::Debug), std::string_view{"DEBUG"});
}

/// Включённые сообщения доходят до sink с нужным уровнем и текстом.
MINIDB_TEST(logging, sink_receives_enabled_messages) {
    LoggingGuard guard;

    std::vector<std::pair<minidb::log::Level, std::string>> captured;
    minidb::log::set_sink([&captured](minidb::log::Level level, std::string_view message) {
        captured.emplace_back(level, std::string(message));
    });
    minidb::log::set_level(minidb::log::Level::Info);

    minidb::log::debug("отладка {}", 1);
    minidb::log::info("привет, {}", "мир");
    minidb::log::error("код {}", 42);

    CHECK_EQ(captured.size(), std::size_t{2});
    CHECK_EQ(captured[0].first, minidb::log::Level::Info);
    CHECK_EQ(captured[0].second, std::string{"привет, мир"});
    CHECK_EQ(captured[1].first, minidb::log::Level::Error);
    CHECK_EQ(captured[1].second, std::string{"код 42"});
}

/// Уровень Error отсекает info/warn/debug.
MINIDB_TEST(logging, level_filters_messages) {
    LoggingGuard guard;

    int calls = 0;
    minidb::log::set_sink([&calls](minidb::log::Level, std::string_view) { ++calls; });
    minidb::log::set_level(minidb::log::Level::Error);

    CHECK(minidb::log::enabled(minidb::log::Level::Error));
    CHECK_FALSE(minidb::log::enabled(minidb::log::Level::Info));

    minidb::log::info("не должно быть");
    minidb::log::warn("и это тоже");
    CHECK_EQ(calls, 0);

    minidb::log::error("а это должно");
    CHECK_EQ(calls, 1);
}

/// Смена уровня сохраняется и влияет на enabled().
MINIDB_TEST(logging, level_roundtrip) {
    LoggingGuard guard;

    minidb::log::set_level(minidb::log::Level::Debug);
    CHECK_EQ(minidb::log::level(), minidb::log::Level::Debug);
    CHECK(minidb::log::enabled(minidb::log::Level::Warn));

    minidb::log::set_level(minidb::log::Level::Warn);
    CHECK_EQ(minidb::log::level(), minidb::log::Level::Warn);
    CHECK_FALSE(minidb::log::enabled(minidb::log::Level::Info));
}
