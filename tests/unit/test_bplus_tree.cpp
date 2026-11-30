// ============================================================================
//  Тесты: B+Tree-индекс
//
//  Проверяют вставку и поиск, диапазонный скан через листья, split узлов
//  на 10 000 ключах, уникальность, удаление и строковые ключи.
// ============================================================================

#include "framework.hpp"
#include "test_utils.hpp"

#include "minidb/common/status.hpp"
#include "minidb/common/type_id.hpp"
#include "minidb/common/value.hpp"
#include "minidb/index/bplus_tree.hpp"
#include "minidb/storage/buffer_pool.hpp"
#include "minidb/storage/disk_manager.hpp"

#include <cstdint>
#include <memory>
#include <string>

using minidb::BPlusTree;
using minidb::BufferPoolManager;
using minidb::DiskManager;
using minidb::RID;
using minidb::StatusCode;
using minidb::TypeId;
using minidb::Value;

namespace {

/// Открыть временный файл, буферный пул и создать пустое дерево.
struct TreeFixture {
    minidb::test::TempFile file;
    std::unique_ptr<DiskManager> disk;
    std::unique_ptr<BufferPoolManager> pool;

    explicit TreeFixture(std::string_view name, TypeId type, bool unique) : file(std::string{name}) {
        auto opened = DiskManager::open(file.path(), true);
        CHECK_TRUE(opened.ok());
        disk = std::move(opened).value();
        pool = std::make_unique<BufferPoolManager>(*disk, 512);
        auto root = BPlusTree::create(*pool, type);
        CHECK_TRUE(root.ok());
        tree = std::make_unique<BPlusTree>(*pool, root.value(), type, unique);
    }

    std::unique_ptr<BPlusTree> tree;
};

}  // namespace

/// Вставка и точечный поиск.
MINIDB_TEST(bplus_tree, insert_and_find) {
    TreeFixture fixture("minidb_bpt_find.mdb", TypeId::Int, false);

    for (int i = 0; i < 500; ++i) {
        const RID rid{static_cast<std::uint32_t>(i / 100), static_cast<std::uint16_t>(i % 100)};
        CHECK_TRUE(fixture.tree->insert(Value::make_int(i), rid).ok());
    }

    for (int i = 0; i < 500; ++i) {
        auto found = fixture.tree->find(Value::make_int(i));
        CHECK_TRUE(found.ok());
        CHECK_TRUE(found.value().has_value());
        CHECK_EQ(found.value()->page_id, static_cast<std::uint32_t>(i / 100));
        CHECK_EQ(found.value()->slot, static_cast<std::uint16_t>(i % 100));
    }

    auto missing = fixture.tree->find(Value::make_int(999));
    CHECK_TRUE(missing.ok());
    CHECK_FALSE(missing.value().has_value());
}

/// Диапазонный скан идёт по ссылкам листьев.
MINIDB_TEST(bplus_tree, range_scan) {
    TreeFixture fixture("minidb_bpt_range.mdb", TypeId::Int, false);

    for (int i = 0; i < 1000; ++i) {
        CHECK_TRUE(fixture.tree->insert(Value::make_int(i), RID{0, static_cast<std::uint16_t>(i)})
                       .ok());
    }

    const Value low = Value::make_int(100);
    const Value high = Value::make_int(199);
    auto rids = fixture.tree->range(&low, &high);
    CHECK_TRUE(rids.ok());
    CHECK_EQ(rids.value().size(), std::size_t{100});
    CHECK_EQ(rids.value().front().slot, static_cast<std::uint16_t>(100));
    CHECK_EQ(rids.value().back().slot, static_cast<std::uint16_t>(199));
}

/// Уникальный индекс запрещает повтор ключа.
MINIDB_TEST(bplus_tree, unique_rejects_duplicate) {
    TreeFixture fixture("minidb_bpt_unique.mdb", TypeId::Int, true);

    CHECK_TRUE(fixture.tree->insert(Value::make_int(7), RID{0, 0}).ok());
    const auto duplicate = fixture.tree->insert(Value::make_int(7), RID{0, 1});
    CHECK_FALSE(duplicate.ok());
    CHECK_EQ(duplicate.code(), StatusCode::UniqueConstraintViolation);
}

/// 10 000 ключей: несколько уровней и split корня.
MINIDB_TEST(bplus_tree, ten_thousand_keys) {
    TreeFixture fixture("minidb_bpt_10k.mdb", TypeId::Int, false);

    constexpr int kCount = 10'000;
    for (int i = 0; i < kCount; ++i) {
        CHECK_TRUE(fixture.tree->insert(Value::make_int(i), RID{0, static_cast<std::uint16_t>(i % 1000)})
                       .ok());
    }

    for (int i = 0; i < kCount; ++i) {
        auto found = fixture.tree->find(Value::make_int(i));
        CHECK_TRUE(found.ok());
        CHECK_TRUE(found.value().has_value());
    }

    const Value low = Value::make_int(0);
    const Value high = Value::make_int(kCount - 1);
    auto all = fixture.tree->range(&low, &high);
    CHECK_TRUE(all.ok());
    CHECK_EQ(all.value().size(), static_cast<std::size_t>(kCount));
}

/// Удаление убирает ключи и пустые листья.
MINIDB_TEST(bplus_tree, remove_keys) {
    TreeFixture fixture("minidb_bpt_remove.mdb", TypeId::Int, false);

    for (int i = 0; i < 300; ++i) {
        CHECK_TRUE(fixture.tree->insert(Value::make_int(i), RID{0, static_cast<std::uint16_t>(i)})
                       .ok());
    }
    for (int i = 0; i < 300; ++i) {
        CHECK_TRUE(fixture.tree->remove(Value::make_int(i), RID{0, static_cast<std::uint16_t>(i)})
                       .ok());
    }

    for (int i = 0; i < 300; ++i) {
        auto found = fixture.tree->find(Value::make_int(i));
        CHECK_TRUE(found.ok());
        CHECK_FALSE(found.value().has_value());
    }
}

/// Строковые ключи упорядочены как VARCHAR.
MINIDB_TEST(bplus_tree, varchar_keys) {
    TreeFixture fixture("minidb_bpt_text.mdb", TypeId::Varchar, false);

    const char* words[] = {"alpha", "beta", "gamma", "delta"};
    for (int i = 0; i < 4; ++i) {
        CHECK_TRUE(fixture.tree->insert(Value::make_varchar(words[i]),
                                        RID{0, static_cast<std::uint16_t>(i)})
                       .ok());
    }

    auto found = fixture.tree->find(Value::make_varchar("gamma"));
    CHECK_TRUE(found.ok());
    CHECK_TRUE(found.value().has_value());
    CHECK_EQ(found.value()->slot, static_cast<std::uint16_t>(2));

    const Value low = Value::make_varchar("beta");
    const Value high = Value::make_varchar("delta");
    auto range = fixture.tree->range(&low, &high);
    CHECK_TRUE(range.ok());
    CHECK_EQ(range.value().size(), std::size_t{2});
}
