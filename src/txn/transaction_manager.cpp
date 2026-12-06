// MiniDB — реализация менеджера транзакций
//
//  Переходы состояний: begin переводит None/Committed/Aborted в Active и выдаёт
//  новый id; commit и rollback завершают активную транзакцию и запоминают
//  результат. Вложенный begin и операции без активной транзакции отклоняются.

#include "minidb/txn/transaction_manager.hpp"

namespace minidb {

/// Начать транзакцию.
Result<std::uint32_t> TransactionManager::begin() {
    if (state_ == TransactionState::Active) {
        return Status::error(StatusCode::TransactionAlreadyActive,
                             "транзакция уже начата");
    }
    current_id_ = next_id_++;
    state_ = TransactionState::Active;
    return current_id_;
}

/// Зафиксировать активную транзакцию.
Status TransactionManager::commit() {
    if (state_ != TransactionState::Active) {
        return Status::error(StatusCode::NoActiveTransaction, "нет активной транзакции");
    }
    state_ = TransactionState::Committed;
    return Status::success();
}

/// Откатить активную транзакцию.
Status TransactionManager::rollback() {
    if (state_ != TransactionState::Active) {
        return Status::error(StatusCode::NoActiveTransaction, "нет активной транзакции");
    }
    state_ = TransactionState::Aborted;
    return Status::success();
}

}  // namespace minidb
