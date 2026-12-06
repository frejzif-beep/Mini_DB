// ============================================================================
//  Тесты: менеджер блокировок (этап 8)
//
//  Проверяют совместимость S/X, очередь ожидания, апгрейд S -> X, таймаут,
//  снятие всех блокировок и обнаружение взаимных блокировок. Многопоточные
//  тесты собирают результат в атомиках и проверяют его в главном потоке.
// ============================================================================

#include "framework.hpp"

#include "minidb/common/status.hpp"
#include "minidb/txn/lock_manager.hpp"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <thread>

using minidb::LockManager;
using minidb::LockMode;
using minidb::LockStats;
using minidb::StatusCode;

namespace {

/// Подождать, пока на ресурсе появится хотя бы один ожидающий.
void wait_for_waiters(const LockManager& locks, std::uint32_t resource,
                      std::size_t count) {
    while (locks.waiters(resource) < count) {
        std::this_thread::sleep_for(std::chrono::milliseconds{1});
    }
}

}  // namespace

/// Две разделяемые блокировки совместимы.
MINIDB_TEST(lock_manager, shared_compatible) {
    LockManager locks;
    CHECK(locks.lock_shared(1, 5).ok());
    CHECK(locks.lock_shared(2, 5).ok());
    CHECK(locks.holds_lock(1, 5));
    CHECK(locks.holds_lock(2, 5));
    CHECK_EQ(locks.holders(5).size(), std::size_t{2});
    CHECK(locks.unlock(1, 5).ok());
    CHECK(locks.is_locked(5));
    CHECK(locks.unlock(2, 5).ok());
    CHECK_FALSE(locks.is_locked(5));
}

/// Монопольная блокировка несовместима с разделяемой: второй ждёт.
MINIDB_TEST(lock_manager, exclusive_blocks_shared) {
    LockManager locks(std::chrono::milliseconds{2000});
    CHECK(locks.lock_exclusive(1, 7).ok());

    std::atomic<bool> granted{false};
    std::thread worker([&]() { granted.store(locks.lock_shared(2, 7).ok()); });
    wait_for_waiters(locks, 7, 1);
    CHECK_FALSE(granted.load());

    CHECK(locks.unlock(1, 7).ok());
    worker.join();
    CHECK_TRUE(granted.load());
    CHECK_TRUE(locks.holds_lock(2, 7));
    CHECK(locks.unlock(2, 7).ok());
}

/// Ожидание блокировки завершается таймаутом.
MINIDB_TEST(lock_manager, timeout) {
    LockManager locks(std::chrono::milliseconds{30});
    CHECK(locks.lock_exclusive(1, 5).ok());

    const auto started = std::chrono::steady_clock::now();
    CHECK_EQ(locks.lock_exclusive(2, 5).code(), StatusCode::LockTimeout);
    const auto elapsed = std::chrono::steady_clock::now() - started;
    CHECK(elapsed >= std::chrono::milliseconds{10});

    CHECK(locks.is_locked(5));
    CHECK(locks.unlock(1, 5).ok());
}

/// Апгрейд S -> X ждёт освобождения других держателей.
MINIDB_TEST(lock_manager, upgrade_waits_for_others) {
    LockManager locks(std::chrono::milliseconds{2000});
    CHECK(locks.lock_shared(1, 3).ok());
    CHECK(locks.lock_shared(2, 3).ok());

    std::atomic<int> code{-1};
    std::thread upgrader(
        [&]() { code.store(static_cast<int>(locks.lock_exclusive(1, 3).code())); });
    wait_for_waiters(locks, 3, 1);
    CHECK_EQ(code.load(), -1);  // апгрейд ещё не выполнен

    CHECK(locks.unlock(2, 3).ok());
    upgrader.join();
    CHECK_EQ(code.load(), static_cast<int>(StatusCode::Ok));
    CHECK(locks.lock_mode(1, 3) == LockMode::Exclusive);
    CHECK(locks.unlock(1, 3).ok());
}

/// Снятие всех блокировок транзакции.
MINIDB_TEST(lock_manager, unlock_all) {
    LockManager locks;
    CHECK(locks.lock_exclusive(1, 1).ok());
    CHECK(locks.lock_shared(1, 2).ok());
    CHECK(locks.holds_lock(1, 1));
    CHECK(locks.holds_lock(1, 2));

    CHECK(locks.unlock_all(1).ok());
    CHECK_FALSE(locks.holds_lock(1, 1));
    CHECK_FALSE(locks.holds_lock(1, 2));
    CHECK_FALSE(locks.is_locked(1));
    CHECK_FALSE(locks.is_locked(2));
}

/// Ожидающие обслуживаются в порядке постановки (FIFO).
MINIDB_TEST(lock_manager, fifo_order) {
    LockManager locks(std::chrono::milliseconds{2000});
    CHECK(locks.lock_exclusive(1, 9).ok());

    std::atomic<int> counter{0};
    std::atomic<int> first{-1};
    std::atomic<int> second{-1};

    std::thread reader([&]() {
        if (locks.lock_shared(2, 9).ok()) {
            first.store(counter.fetch_add(1));
        }
    });
    wait_for_waiters(locks, 9, 1);

    std::thread writer([&]() {
        if (locks.lock_exclusive(3, 9).ok()) {
            second.store(counter.fetch_add(1));
        }
    });
    wait_for_waiters(locks, 9, 2);

    CHECK(locks.unlock(1, 9).ok());
    reader.join();
    CHECK_EQ(first.load(), 0);

    CHECK(locks.unlock(2, 9).ok());
    writer.join();
    CHECK_EQ(second.load(), 1);
}

/// Взаимная блокировка распознаётся: один из потоков получает ошибку.
MINIDB_TEST(lock_manager, deadlock_detected) {
    LockManager locks(std::chrono::milliseconds{3000});
    CHECK(locks.lock_exclusive(1, 1).ok());
    CHECK(locks.lock_exclusive(2, 2).ok());

    std::atomic<int> code_a{0};
    std::atomic<int> code_b{0};

    // Транзакция 1 держит ресурс 1 и хочет ресурс 2 (ждёт).
    std::thread a([&]() { code_a.store(static_cast<int>(locks.lock_exclusive(1, 2).code())); });
    wait_for_waiters(locks, 2, 1);

    // Транзакция 2 держит ресурс 2 и хочет ресурс 1 — это и есть цикл.
    std::thread b([&]() { code_b.store(static_cast<int>(locks.lock_exclusive(2, 1).code())); });
    b.join();
    CHECK_EQ(code_b.load(), static_cast<int>(StatusCode::DeadlockDetected));

    // Освобождаем ресурс, чтобы первый поток продолжил.
    CHECK(locks.unlock(2, 2).ok());
    a.join();
    CHECK_EQ(code_a.load(), static_cast<int>(StatusCode::Ok));
}

/// Счётчики статистики отражают выдачи, снятия и таймауты.
MINIDB_TEST(lock_manager, stats_counters) {
    LockManager locks(std::chrono::milliseconds{30});
    CHECK(locks.lock_shared(1, 1).ok());
    CHECK(locks.lock_exclusive(1, 1).ok());  // апгрейд — тоже выдача
    CHECK(locks.unlock(1, 1).ok());

    LockStats snapshot = locks.stats();
    CHECK_EQ(snapshot.granted, std::uint64_t{2});
    CHECK_EQ(snapshot.released, std::uint64_t{1});

    CHECK(locks.lock_exclusive(2, 1).ok());
    CHECK_EQ(locks.lock_exclusive(3, 1).code(), StatusCode::LockTimeout);
    snapshot = locks.stats();
    CHECK_EQ(snapshot.timeouts, std::uint64_t{1});
}
