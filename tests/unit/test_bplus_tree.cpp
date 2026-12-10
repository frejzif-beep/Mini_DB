// ============================================================================
//  Тесты: B+Tree-индекс
//
//  Проверяют вставку и поиск, диапазонный скан через листья и уникальность.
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
