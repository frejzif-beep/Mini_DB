// ============================================================================
//  MiniDB — логирование
//
//  Уровни ERROR/WARN/INFO/DEBUG, глобальный потокобезопасный логгер,
//  шаблонные функции log::info("...", args) с проверкой уровня ещё до
//  форматирования, подмена приёмника (sink) для тестов.
// ============================================================================

#pragma once

#include <atomic>
#include <cstdint>
#include <format>
#include <functional>
#include <mutex>
#include <optional>
#include <ostream>
#include <string>
#include <string_view>
#include <utility>

namespace minidb::log {

/// Уровни логирования. Чем больше значение, тем подробнее вывод.
enum class Level : std::uint8_t {
    Error = 0,
    Warn = 1,
    Info = 2,
    Debug = 3,
};

[[nodiscard]] std::string_view level_name(Level level) noexcept;

inline std::ostream& operator<<(std::ostream& os, Level level) {
    return os << level_name(level);
}

/// Разбор уровня из текста: "error", "warn"/"warning", "info", "debug".
/// Регистр не важен. Неизвестное значение — `std::nullopt`.
[[nodiscard]] std::optional<Level> parse_level(std::string_view text);

/// Приёмник сообщений. Используется тестами и будущим перенаправлением логов.
using Sink = std::function<void(Level, std::string_view)>;

/// Глобальный логгер MiniDB. Потокобезопасен.
class Logger {
public:
    static Logger& instance();

    void set_level(Level level) noexcept;
    [[nodiscard]] Level level() const noexcept;
    [[nodiscard]] bool enabled(Level level) const noexcept;

    /// Установить приёмник (например, для тестов). `nullptr` возвращает вывод в stderr.
    void set_sink(Sink sink);
    void reset_sink();

    /// Записать сообщение, если уровень включён.
    void write(Level level, std::string_view message);

private:
    Logger() = default;

    std::atomic<Level> level_{Level::Info};
    std::mutex mutex_;
    Sink sink_;
};

void set_level(Level level) noexcept;
[[nodiscard]] Level level() noexcept;
[[nodiscard]] bool enabled(Level level) noexcept;
void set_sink(Sink sink);
void reset_sink();
void write(Level level, std::string_view message);

/// Форматированное сообщение с проверкой уровня.
template <typename... Args>
void log(Level message_level, std::format_string<Args...> fmt, Args&&... args) {
    if (!enabled(message_level)) {
        return;
    }
    write(message_level, std::format(fmt, std::forward<Args>(args)...));
}

template <typename... Args>
void error(std::format_string<Args...> fmt, Args&&... args) {
    log(Level::Error, fmt, std::forward<Args>(args)...);
}

template <typename... Args>
void warn(std::format_string<Args...> fmt, Args&&... args) {
    log(Level::Warn, fmt, std::forward<Args>(args)...);
}

template <typename... Args>
void info(std::format_string<Args...> fmt, Args&&... args) {
    log(Level::Info, fmt, std::forward<Args>(args)...);
}

template <typename... Args>
void debug(std::format_string<Args...> fmt, Args&&... args) {
    log(Level::Debug, fmt, std::forward<Args>(args)...);
}

}  // namespace minidb::log
