// MiniDB — менеджер транзакций
//
//  Простое состояние транзакции: ACTIVE -> COMMITTED/ABORTED. Менеджер хранит
//  текущий id, запрещает вложенные BEGIN и операции без активной транзакции.
//  Он не пишет журнал сам — это делает WriteAheadLog, а Database связывает их.

#pragma once

#include "minidb/common/result.hpp"

#include <cstdint>
#include <string_view>

namespace minidb {

/// Состояние транзакции.
enum class TransactionState : std::uint8_t {
    None = 0,   ///< транзакции нет
    Active,     ///< транзакция выполняется
    Committed,  ///< последняя транзакция зафиксирована
    Aborted,    ///< последняя транзакция откачена
};

/// Имя состояния (для логов и тестов).
[[nodiscard]] constexpr std::string_view transaction_state_name(
    TransactionState state) noexcept {
    switch (state) {
        case TransactionState::None: return "None";
        case TransactionState::Active: return "Active";
        case TransactionState::Committed: return "Committed";
        case TransactionState::Aborted: return "Aborted";
    }
    return "None";
}

/// Менеджер состояний транзакций.
class TransactionManager {
public:
    /// Начать транзакцию; вернуть её id.
    [[nodiscard]] Result<std::uint32_t> begin();

    /// Зафиксировать активную транзакцию.
    [[nodiscard]] Status commit();

    /// Откатить активную транзакцию.
    [[nodiscard]] Status rollback();

    /// Есть ли активная транзакция.
    [[nodiscard]] bool active() const noexcept { return state_ == TransactionState::Active; }

    /// Текущее состояние.
    [[nodiscard]] TransactionState state() const noexcept { return state_; }

    /// Id активной (или последней) транзакции.
    [[nodiscard]] std::uint32_t current_id() const noexcept { return current_id_; }

private:
    TransactionState state_ = TransactionState::None;
    std::uint32_t current_id_ = 0;
    std::uint32_t next_id_ = 1;
};

}  // namespace minidb
