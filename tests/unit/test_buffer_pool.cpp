// ============================================================================
//  Тесты: буферный пул
//
//  Проверяют pin/unpin, попадания в кэш и сброс страницы на диск.
// ============================================================================

#include "framework.hpp"
#include "test_utils.hpp"

#include "minidb/storage/buffer_pool.hpp"
#include "minidb/storage/disk_manager.hpp"

#include <cstring>
#include <vector>

using minidb::BufferPoolManager;
using minidb::DiskManager;
using minidb::Page;

/// Новая страница, pin/unpin и повторное чтение из кэша.
MINIDB_TEST(buffer_pool, fetch_and_hit) {
    minidb::test::TempFile file("minidb_pool_hit.mdb");
    auto opened = DiskManager::open(file.path(), true);
    CHECK_TRUE(opened.ok());
    DiskManager& disk = *opened.value();
    BufferPoolManager pool(disk, 4);

    std::uint32_t page_id = minidb::kInvalidPageId;
    auto page = pool.new_page(page_id);
    CHECK_TRUE(page.ok());
    std::memcpy(page.value()->data() + 64, "abc", 3);
    CHECK_TRUE(pool.unpin_page(page_id, true).ok());

    auto again = pool.fetch_page(page_id);
    CHECK_TRUE(again.ok());
    CHECK_EQ(std::memcmp(again.value()->data() + 64, "abc", 3), 0);
    CHECK_TRUE(pool.hits() >= 1);
    CHECK_TRUE(pool.unpin_page(page_id, false).ok());

    CHECK_TRUE(pool.flush_all().ok());
    Page disk_page;
    CHECK_TRUE(disk.read_page(page_id, disk_page).ok());
    CHECK_EQ(std::memcmp(disk_page.data() + 64, "abc", 3), 0);
}
