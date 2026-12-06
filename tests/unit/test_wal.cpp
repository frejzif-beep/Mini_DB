// ============================================================================
//  Тесты: журнал упреждающей записи и менеджер транзакций
//
//  Проверяют запись и чтение Begin/PageUpdate/Commit, CRC32 и обрыв последней
//  записи (torn write), очистку журнала, а также состояния TransactionManager.
// ============================================================================

#include "framework.hpp"
#include "test_utils.hpp"

#include "minidb/txn/transaction_manager.hpp"
#include "minidb/txn/write_ahead_log.hpp"

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <vector>

using minidb::StatusCode;
using minidb::TransactionManager;
using minidb::TransactionState;
using minidb::WalRecordType;
using minidb::WriteAheadLog;

namespace {

/// Удалить файл, если он есть.
void remove_file(const std::string& path) {
    std::error_code error;
    std::filesystem::remove(path, error);
}

}  // namespace

/// Записи Begin/PageUpdate/Commit читаются обратно.
MINIDB_TEST(wal, log_and_replay) {
    minidb::test::TempFile file("minidb_wal_roundtrip.wal");

    auto opened = WriteAheadLog::open(file.path(), true);
    CHECK_TRUE(opened.ok());
    WriteAheadLog& log = *opened.value();

    CHECK_TRUE(log.log_begin(1).ok());
    const std::vector<std::uint8_t> before(4096, 1);
    const std::vector<std::uint8_t> after(4096, 2);
    CHECK_TRUE(log.log_update(1, 7, before, after).ok());
    CHECK_TRUE(log.log_commit(1).ok());
    CHECK_TRUE(log.sync().ok());

    auto records = log.read_all();
    CHECK_TRUE(records.ok());
    CHECK_EQ(records.value().size(), std::size_t{3});
    CHECK(records.value()[0].type == WalRecordType::Begin);
    CHECK_EQ(records.value()[0].txn_id, std::uint32_t{1});
    CHECK(records.value()[1].type == WalRecordType::PageUpdate);
    CHECK_EQ(records.value()[1].page_id, std::uint32_t{7});
    CHECK_EQ(records.value()[1].before.size(), std::size_t{4096});
    CHECK_EQ(records.value()[1].after.size(), std::size_t{4096});
    CHECK_EQ(records.value()[1].before[0], std::uint8_t{1});
    CHECK_EQ(records.value()[1].after[0], std::uint8_t{2});
    CHECK(records.value()[2].type == WalRecordType::Commit);

    CHECK_TRUE(log.reset().ok());
    auto cleared = log.read_all();
    CHECK_TRUE(cleared.ok());
    CHECK_EQ(cleared.value().size(), std::size_t{0});

    remove_file(file.path());
}

/// Обрыв последней записи игнорируется, целые записи остаются.
MINIDB_TEST(wal, torn_write_ignored) {
    minidb::test::TempFile file("minidb_wal_torn.wal");

    {
        auto opened = WriteAheadLog::open(file.path(), true);
        CHECK_TRUE(opened.ok());
        WriteAheadLog& log = *opened.value();
        CHECK_TRUE(log.log_begin(1).ok());
        const std::vector<std::uint8_t> image(4096, 9);
        CHECK_TRUE(log.log_update(1, 3, image, image).ok());
        CHECK_TRUE(log.sync().ok());
    }

    // Дописываем «хвост» незавершённой записи.
    {
        std::FILE* file_handle = std::fopen(file.path().c_str(), "ab");
        CHECK_TRUE(file_handle != nullptr);
        const std::uint8_t garbage[11] = {0x31, 0x4C, 0x41, 0x57, 1, 0, 0, 0, 0, 0, 0};
        CHECK_EQ(std::fwrite(garbage, 1, sizeof(garbage), file_handle), sizeof(garbage));
        std::fclose(file_handle);
    }

    auto reopened = WriteAheadLog::open(file.path(), false);
    CHECK_TRUE(reopened.ok());
    auto records = reopened.value()->read_all();
    CHECK_TRUE(records.ok());
    CHECK_EQ(records.value().size(), std::size_t{2});
    CHECK(records.value()[0].type == WalRecordType::Begin);
    CHECK(records.value()[1].type == WalRecordType::PageUpdate);

    remove_file(file.path());
}

/// Состояния менеджера транзакций и ошибки переходов.
MINIDB_TEST(transaction_manager, states_and_errors) {
    TransactionManager manager;
    CHECK_FALSE(manager.active());
    CHECK(manager.state() == TransactionState::None);

    auto first = manager.begin();
    CHECK_TRUE(first.ok());
    CHECK_EQ(first.value(), std::uint32_t{1});
    CHECK(manager.active());
    CHECK(manager.state() == TransactionState::Active);

    auto nested = manager.begin();
    CHECK_FALSE(nested.ok());
    CHECK_EQ(nested.status().code(), StatusCode::TransactionAlreadyActive);

    CHECK_TRUE(manager.commit().ok());
    CHECK_FALSE(manager.active());
    CHECK(manager.state() == TransactionState::Committed);

    const minidb::Status extra_commit = manager.commit();
    CHECK_FALSE(extra_commit.ok());
    CHECK_EQ(extra_commit.code(), StatusCode::NoActiveTransaction);

    auto second = manager.begin();
    CHECK_TRUE(second.ok());
    CHECK_EQ(second.value(), std::uint32_t{2});
    CHECK_TRUE(manager.rollback().ok());
    CHECK(manager.state() == TransactionState::Aborted);
    const minidb::Status extra_rollback = manager.rollback();
    CHECK_EQ(extra_rollback.code(), StatusCode::NoActiveTransaction);
}
