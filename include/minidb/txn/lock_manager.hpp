// MiniDB — менеджер блокировок
//
//  Блокировки на уровне ресурсов (страниц): разделяемые (Shared) и монопольные
//  (Exclusive). Несовместимые запросы встают в очередь ожидания (FIFO) на
//  condition_variable. Поддерживаются таймаут ожидания (LockTimeout) и
//  обнаружение взаимных блокировок по графу ожидания (DeadlockDetected).
//  Есть апгрейд S -> X. Менеджер потокобезопасен.

#pragma once

#include "minidb/common/result.hpp"

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <mutex>
#include <optional>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace minidb {

/// Режим блокировки.
enum class LockMode : std::uint8_t {
    Shared = 1,    ///< разделяемая (чтение)
    Exclusive = 2, ///< монопольная (запись)
};

/// Имя режима блокировки.
[[nodiscard]] constexpr std::string_view lock_mode_name(LockMode mode) noexcept {
    return mode == LockMode::Exclusive ? "Exclusive" : "Shared";
}

/// Совместимы ли два режима (могут ли сосуществовать на одном ресурсе).
[[nodiscard]] constexpr bool locks_compatible(LockMode left, LockMode right) noexcept {
    return left == LockMode::Shared && right == LockMode::Shared;
}

/// Снимок статистики менеджера блокировок.
struct LockStats {
    std::uint64_t granted = 0;   ///< выдано блокировок
    std::uint64_t waits = 0;     ///< запросов, вставших в ожидание
    std::uint64_t timeouts = 0;  ///< ожиданий, завершившихся таймаутом
    std::uint64_t deadlocks = 0; ///< обнаруженных взаимных блокировок
    std::uint64_t released = 0;  ///< снятых блокировок
};

/// Менеджер блокировок S/X с очередью ожидания и детекцией взаимных блокировок.
class LockManager {
public:
    /// Создать менеджер; `timeout` — максимальное время ожидания блокировки.
    explicit LockManager(std::chrono::milliseconds timeout = std::chrono::milliseconds{5000});

    ~LockManager() = default;

    LockManager(const LockManager&) = delete;
    LockManager& operator=(const LockManager&) = delete;

    /// Запросить разделяемую блокировку.
    [[nodiscard]] Status lock_shared(std::uint32_t txn_id, std::uint32_t resource);

    /// Запросить монопольную блокировку (в том числе апгрейд S -> X).
    [[nodiscard]] Status lock_exclusive(std::uint32_t txn_id, std::uint32_t resource);

    /// Снять блокировку ресурса у транзакции (идемпотентно).
    [[nodiscard]] Status unlock(std::uint32_t txn_id, std::uint32_t resource);

    /// Снять все блокировки транзакции (COMMIT/ROLLBACK).
    Status unlock_all(std::uint32_t txn_id);

    /// Режим блокировки транзакции на ресурсе, если она его держит.
    [[nodiscard]] std::optional<LockMode> lock_mode(std::uint32_t txn_id,
                                                    std::uint32_t resource) const;

    /// Держит ли транзакция блокировку ресурса.
    [[nodiscard]] bool holds_lock(std::uint32_t txn_id, std::uint32_t resource) const;

    /// Есть ли на ресурсе хоть одна блокировка.
    [[nodiscard]] bool is_locked(std::uint32_t resource) const;

    /// Транзакции, держащие ресурс.
    [[nodiscard]] std::vector<std::uint32_t> holders(std::uint32_t resource) const;

    /// Число ожидающих на ресурсе.
    [[nodiscard]] std::size_t waiters(std::uint32_t resource) const;

    /// Задать таймаут ожидания.
    void set_timeout(std::chrono::milliseconds timeout) noexcept;

    /// Текущий таймаут ожидания.
    [[nodiscard]] std::chrono::milliseconds timeout() const noexcept;

    /// Снимок статистики.
    [[nodiscard]] LockStats stats() const;

private:
    /// Держатель или ожидающий блокировки.
    struct Waiter {
        std::uint32_t txn_id = 0;
        LockMode mode = LockMode::Shared;
    };

    /// Общая логика захвата блокировки в заданном режиме.
    [[nodiscard]] Status acquire(std::uint32_t txn_id, std::uint32_t resource, LockMode mode);

    /// Может ли запрос быть выдан прямо сейчас (с учётом очереди).
    [[nodiscard]] bool can_grant(std::uint32_t txn_id, std::uint32_t resource,
                                 LockMode mode) const;

    /// Есть ли конфликт запроса с текущими держателями ресурса.
    [[nodiscard]] bool conflicts_with_holders(std::uint32_t txn_id, std::uint32_t resource,
                                              LockMode mode) const;

    /// Проверить, создаст ли ожидание цикл в графе ожидания.
    [[nodiscard]] bool would_deadlock(std::uint32_t txn_id, std::uint32_t resource,
                                      LockMode mode) const;

    /// Построить граф ожидания «кто кого ждёт».
    [[nodiscard]] std::unordered_map<std::uint32_t, std::unordered_set<std::uint32_t>>
    build_wait_for() const;

    /// Выдать/обновить блокировку транзакции на ресурсе.
    void grant(std::uint32_t txn_id, std::uint32_t resource, LockMode mode);

    /// Удалить блокировку транзакции с ресурса; `true`, если что-то удалили.
    bool remove_lock(std::uint32_t txn_id, std::uint32_t resource);

    /// Убрать ожидающий запрос транзакции из очереди ресурса.
    void drop_waiter(std::uint32_t resource, std::uint32_t txn_id);

    /// Режим транзакции на ресурсе без захвата мьютекса.
    [[nodiscard]] std::optional<LockMode> mode_locked(std::uint32_t txn_id,
                                                      std::uint32_t resource) const;

    std::chrono::milliseconds timeout_;
    mutable std::mutex mutex_;
    std::condition_variable cv_;
    std::unordered_map<std::uint32_t, std::vector<Waiter>> held_;      ///< ресурс -> держатели
    std::unordered_map<std::uint32_t, std::deque<Waiter>> waiting_;    ///< ресурс -> очередь
    LockStats stats_;
};

}  // namespace minidb
