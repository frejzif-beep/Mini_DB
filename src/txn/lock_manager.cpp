// MiniDB — реализация менеджера блокировок
//
//  Совместимость: S+S совместимы, S+X и X+X конфликтуют. Запрос, которому
//  мешают держатели или более ранние ожидающие, встаёт в очередь. Перед
//  ожиданием строится граф «кто кого ждёт»; если появляется цикл — возвращается
//  DeadlockDetected. Таймаут ожидания даёт LockTimeout. Апгрейд S -> X — это
//  обычный захват X тем же владельцем (собственная S-блокировка не мешает).

#include "minidb/txn/lock_manager.hpp"

#include "minidb/common/status.hpp"

#include <algorithm>
#include <format>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace minidb {
namespace {

/// Достаточно ли текущего режима для запрошенного.
bool mode_covers(LockMode held, LockMode requested) noexcept {
    return held == LockMode::Exclusive || held == requested;
}

/// Есть ли путь от `start` к `target` по рёбрам графа ожидания.
bool reaches(const std::unordered_map<std::uint32_t, std::unordered_set<std::uint32_t>>& graph,
             std::uint32_t start, std::uint32_t target) {
    std::unordered_set<std::uint32_t> visited;
    std::vector<std::uint32_t> stack{start};
    visited.insert(start);
    while (!stack.empty()) {
        const std::uint32_t current = stack.back();
        stack.pop_back();
        const auto found = graph.find(current);
        if (found == graph.end()) {
            continue;
        }
        for (const std::uint32_t next : found->second) {
            if (next == target) {
                return true;
            }
            if (visited.insert(next).second) {
                stack.push_back(next);
            }
        }
    }
    return false;
}

}  // namespace

/// Создать менеджер блокировок.
LockManager::LockManager(std::chrono::milliseconds timeout) : timeout_(timeout) {}

/// Режим транзакции на ресурсе без захвата мьютекса.
std::optional<LockMode> LockManager::mode_locked(std::uint32_t txn_id,
                                                 std::uint32_t resource) const {
    const auto found = held_.find(resource);
    if (found == held_.end()) {
        return std::nullopt;
    }
    for (const Waiter& waiter : found->second) {
        if (waiter.txn_id == txn_id) {
            return waiter.mode;
        }
    }
    return std::nullopt;
}

/// Есть ли конфликт запроса с текущими держателями ресурса.
bool LockManager::conflicts_with_holders(std::uint32_t txn_id, std::uint32_t resource,
                                         LockMode mode) const {
    const auto found = held_.find(resource);
    if (found == held_.end()) {
        return false;
    }
    for (const Waiter& holder : found->second) {
        if (holder.txn_id == txn_id) {
            continue;
        }
        if (!locks_compatible(holder.mode, mode)) {
            return true;
        }
    }
    return false;
}

/// Может ли запрос быть выдан прямо сейчас (с учётом очереди).
bool LockManager::can_grant(std::uint32_t txn_id, std::uint32_t resource,
                            LockMode mode) const {
    if (conflicts_with_holders(txn_id, resource, mode)) {
        return false;
    }
    const auto queue = waiting_.find(resource);
    if (queue == waiting_.end()) {
        return true;
    }
    // Более ранние ожидающие с конфликтующим режимом не пускают вперёд (FIFO).
    for (const Waiter& waiter : queue->second) {
        if (waiter.txn_id == txn_id) {
            break;
        }
        if (!locks_compatible(waiter.mode, mode)) {
            return false;
        }
    }
    return true;
}

/// Построить граф ожидания «кто кого ждёт».
std::unordered_map<std::uint32_t, std::unordered_set<std::uint32_t>>
LockManager::build_wait_for() const {
    std::unordered_map<std::uint32_t, std::unordered_set<std::uint32_t>> graph;
    for (const auto& [resource, queue] : waiting_) {
        const auto holders = held_.find(resource);
        std::vector<Waiter> earlier;
        for (const Waiter& waiter : queue) {
            auto& edges = graph[waiter.txn_id];
            if (holders != held_.end()) {
                for (const Waiter& holder : holders->second) {
                    if (holder.txn_id != waiter.txn_id &&
                        !locks_compatible(holder.mode, waiter.mode)) {
                        edges.insert(holder.txn_id);
                    }
                }
            }
            for (const Waiter& ahead : earlier) {
                if (ahead.txn_id != waiter.txn_id &&
                    !locks_compatible(ahead.mode, waiter.mode)) {
                    edges.insert(ahead.txn_id);
                }
            }
            earlier.push_back(waiter);
        }
    }
    return graph;
}

/// Проверить, создаст ли ожидание цикл в графе ожидания.
bool LockManager::would_deadlock(std::uint32_t txn_id, std::uint32_t resource,
                                 LockMode mode) const {
    auto graph = build_wait_for();
    auto& edges = graph[txn_id];

    const auto holders = held_.find(resource);
    if (holders != held_.end()) {
        for (const Waiter& holder : holders->second) {
            if (holder.txn_id != txn_id && !locks_compatible(holder.mode, mode)) {
                edges.insert(holder.txn_id);
            }
        }
    }
    const auto queue = waiting_.find(resource);
    if (queue != waiting_.end()) {
        for (const Waiter& waiter : queue->second) {
            if (waiter.txn_id != txn_id && !locks_compatible(waiter.mode, mode)) {
                edges.insert(waiter.txn_id);
            }
        }
    }
    return reaches(graph, txn_id, txn_id);
}

/// Выдать/обновить блокировку транзакции на ресурсе.
void LockManager::grant(std::uint32_t txn_id, std::uint32_t resource, LockMode mode) {
    auto& holders = held_[resource];
    for (Waiter& holder : holders) {
        if (holder.txn_id == txn_id) {
            holder.mode = mode;
            return;
        }
    }
    holders.push_back(Waiter{txn_id, mode});
}

/// Удалить блокировку транзакции с ресурса.
bool LockManager::remove_lock(std::uint32_t txn_id, std::uint32_t resource) {
    const auto found = held_.find(resource);
    if (found == held_.end()) {
        return false;
    }
    auto& holders = found->second;
    const auto removed = std::erase_if(
        holders, [txn_id](const Waiter& holder) { return holder.txn_id == txn_id; });
    if (holders.empty()) {
        held_.erase(found);
    }
    return removed > 0;
}

/// Убрать ожидающий запрос транзакции из очереди ресурса.
void LockManager::drop_waiter(std::uint32_t resource, std::uint32_t txn_id) {
    const auto found = waiting_.find(resource);
    if (found == waiting_.end()) {
        return;
    }
    std::erase_if(found->second,
                  [txn_id](const Waiter& waiter) { return waiter.txn_id == txn_id; });
    if (found->second.empty()) {
        waiting_.erase(found);
    }
}

/// Общая логика захвата блокировки.
Status LockManager::acquire(std::uint32_t txn_id, std::uint32_t resource, LockMode mode) {
    std::unique_lock<std::mutex> lock(mutex_);

    if (const auto held = mode_locked(txn_id, resource); held && mode_covers(*held, mode)) {
        ++stats_.granted;
        return Status::success();
    }

    if (can_grant(txn_id, resource, mode)) {
        grant(txn_id, resource, mode);
        ++stats_.granted;
        return Status::success();
    }

    if (would_deadlock(txn_id, resource, mode)) {
        ++stats_.deadlocks;
        return Status::error(StatusCode::DeadlockDetected,
                             std::format("транзакция {} и ресурс {}: обнаружена взаимная "
                                         "блокировка",
                                         txn_id, resource));
    }

    waiting_[resource].push_back(Waiter{txn_id, mode});
    ++stats_.waits;

    const auto granted = cv_.wait_for(lock, timeout_, [&]() {
        if (!can_grant(txn_id, resource, mode)) {
            return false;
        }
        drop_waiter(resource, txn_id);
        grant(txn_id, resource, mode);
        return true;
    });

    if (granted) {
        ++stats_.granted;
        return Status::success();
    }

    drop_waiter(resource, txn_id);
    ++stats_.timeouts;
    return Status::error(StatusCode::LockTimeout,
                         std::format("транзакция {} не дождалась блокировки ресурса {}",
                                     txn_id, resource));
}

/// Запросить разделяемую блокировку.
Status LockManager::lock_shared(std::uint32_t txn_id, std::uint32_t resource) {
    return acquire(txn_id, resource, LockMode::Shared);
}

/// Запросить монопольную блокировку.
Status LockManager::lock_exclusive(std::uint32_t txn_id, std::uint32_t resource) {
    return acquire(txn_id, resource, LockMode::Exclusive);
}

/// Снять блокировку ресурса у транзакции.
Status LockManager::unlock(std::uint32_t txn_id, std::uint32_t resource) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (remove_lock(txn_id, resource)) {
        ++stats_.released;
        cv_.notify_all();
    }
    return Status::success();
}

/// Снять все блокировки транзакции.
Status LockManager::unlock_all(std::uint32_t txn_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto it = held_.begin(); it != held_.end();) {
        auto& holders = it->second;
        const auto before = holders.size();
        std::erase_if(holders, [txn_id](const Waiter& holder) {
            return holder.txn_id == txn_id;
        });
        stats_.released += before - holders.size();
        if (holders.empty()) {
            it = held_.erase(it);
        } else {
            ++it;
        }
    }
    for (auto& [resource, queue] : waiting_) {
        (void)resource;
        std::erase_if(queue, [txn_id](const Waiter& waiter) {
            return waiter.txn_id == txn_id;
        });
    }
    cv_.notify_all();
    return Status::success();
}

/// Режим блокировки транзакции на ресурсе.
std::optional<LockMode> LockManager::lock_mode(std::uint32_t txn_id,
                                               std::uint32_t resource) const {
    std::lock_guard<std::mutex> lock(mutex_);
    return mode_locked(txn_id, resource);
}

/// Держит ли транзакция блокировку ресурса.
bool LockManager::holds_lock(std::uint32_t txn_id, std::uint32_t resource) const {
    return lock_mode(txn_id, resource).has_value();
}

/// Есть ли на ресурсе хоть одна блокировка.
bool LockManager::is_locked(std::uint32_t resource) const {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto found = held_.find(resource);
    return found != held_.end() && !found->second.empty();
}

/// Транзакции, держащие ресурс.
std::vector<std::uint32_t> LockManager::holders(std::uint32_t resource) const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<std::uint32_t> result;
    const auto found = held_.find(resource);
    if (found != held_.end()) {
        for (const Waiter& holder : found->second) {
            result.push_back(holder.txn_id);
        }
    }
    return result;
}

/// Число ожидающих на ресурсе.
std::size_t LockManager::waiters(std::uint32_t resource) const {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto found = waiting_.find(resource);
    return found == waiting_.end() ? 0 : found->second.size();
}

/// Задать таймаут ожидания.
void LockManager::set_timeout(std::chrono::milliseconds timeout) noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    timeout_ = timeout;
}

/// Текущий таймаут ожидания.
std::chrono::milliseconds LockManager::timeout() const noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    return timeout_;
}

/// Снимок статистики.
LockStats LockManager::stats() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return stats_;
}

}  // namespace minidb
