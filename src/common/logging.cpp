// MiniDB — реализация логгера
//
//  Вывод строки с меткой времени и уровнем в stderr, разбор уровня из
//  текста, потокобезопасная смена уровня и приёмника сообщений.

#include "minidb/common/logging.hpp"

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <format>
#include <iostream>
#include <string>

namespace minidb::log {
namespace {

/// Текущее локальное время с миллисекундами: "2026-11-17 23:35:26.568".
std::string timestamp_now() {
    using namespace std::chrono;

    const auto now = system_clock::now();
    const auto seconds = system_clock::to_time_t(now);
    const auto millis = duration_cast<milliseconds>(now.time_since_epoch()) % 1000;

    std::tm local_time{};
#if defined(_WIN32)
    localtime_s(&local_time, &seconds);
#else
    localtime_r(&seconds, &local_time);
#endif

    char buffer[32]{};
    std::strftime(buffer, sizeof(buffer), "%Y-%m-%d %H:%M:%S", &local_time);
    return std::format("{}.{:03d}", buffer, static_cast<int>(millis.count()));
}

/// Собрать итоговую строку лога: время, уровень, сообщение.
std::string format_line(Level level, std::string_view message) {
    return std::format("[{}] [{:<5}] {}", timestamp_now(), level_name(level), message);
}

}  // namespace

/// Вернуть текстовое имя уровня.
std::string_view level_name(Level level) noexcept {
    switch (level) {
        case Level::Error: return "ERROR";
        case Level::Warn: return "WARN";
        case Level::Info: return "INFO";
        case Level::Debug: return "DEBUG";
    }
    return "UNKNOWN";
}

/// Разобрать уровень из строки без учёта регистра.
std::optional<Level> parse_level(std::string_view text) {
    std::string normalized;
    normalized.reserve(text.size());

    for (const char symbol : text) {
        const bool is_upper = symbol >= 'A' && symbol <= 'Z';
        normalized.push_back(is_upper ? static_cast<char>(symbol - 'A' + 'a') : symbol);
    }

    if (normalized == "error" || normalized == "err") {
        return Level::Error;
    }
    if (normalized == "warn" || normalized == "warning") {
        return Level::Warn;
    }
    if (normalized == "info") {
        return Level::Info;
    }
    if (normalized == "debug") {
        return Level::Debug;
    }
    return std::nullopt;
}

/// Получить единственный экземпляр логгера.
Logger& Logger::instance() {
    static Logger logger;
    return logger;
}

/// Атомарно сменить минимальный уровень.
void Logger::set_level(Level level) noexcept {
    level_.store(level, std::memory_order_relaxed);
}

/// Прочитать текущий уровень.
Level Logger::level() const noexcept {
    return level_.load(std::memory_order_relaxed);
}

/// Проверить, будет ли сообщение этого уровня выведено.
bool Logger::enabled(Level level) const noexcept {
    return static_cast<std::uint8_t>(level) <= static_cast<std::uint8_t>(this->level());
}

/// Подменить приёмник сообщений (например, в тестах).
void Logger::set_sink(Sink sink) {
    std::lock_guard<std::mutex> lock(mutex_);
    sink_ = std::move(sink);
}

/// Убрать подменённый приёмник и вернуть вывод в stderr.
void Logger::reset_sink() {
    std::lock_guard<std::mutex> lock(mutex_);
    sink_ = nullptr;
}

/// Записать сообщение: в sink, если он задан, иначе в stderr.
void Logger::write(Level message_level, std::string_view message) {
    if (!enabled(message_level)) {
        return;
    }

    std::lock_guard<std::mutex> lock(mutex_);
    if (sink_) {
        sink_(message_level, message);
        return;
    }
    std::cerr << format_line(message_level, message) << '\n';
}

/// Сменить уровень глобального логгера.
void set_level(Level level) noexcept {
    Logger::instance().set_level(level);
}

/// Узнать уровень глобального логгера.
Level level() noexcept {
    return Logger::instance().level();
}

/// Проверить, включён ли уровень в глобальном логгере.
bool enabled(Level level) noexcept {
    return Logger::instance().enabled(level);
}

/// Подменить приёмник глобального логгера.
void set_sink(Sink sink) {
    Logger::instance().set_sink(std::move(sink));
}

/// Вернуть вывод глобального логгера в stderr.
void reset_sink() {
    Logger::instance().reset_sink();
}

/// Записать сообщение в глобальный логгер.
void write(Level level, std::string_view message) {
    Logger::instance().write(level, message);
}

}  // namespace minidb::log
