// ============================================================================
//  Тесты: TableHeap
//
//  Проверяют вставку кортежей в цепочку страниц, сканирование, подсчёт и
//  переход на несколько страниц.
// ============================================================================

#include "framework.hpp"
#include "test_utils.hpp"

#include "minidb/storage/buffer_pool.hpp"
#include "minidb/storage/disk_manager.hpp"
#include "minidb/storage/table_heap.hpp"

#include <cstdint>
#include <vector>

using minidb::BufferPoolManager;
using minidb::DiskManager;
using minidb::TableHeap;

namespace {

/// Кортеж из `size` байтов с заданным первым байтом.
std::vector<std::uint8_t> make_tuple(std::uint8_t first, std::size_t size) {
    std::vector<std::uint8_t> data(size, 0x5A);
    data[0] = first;
    return data;
}

}  // namespace

/// Вставка, сканирование и подсчёт.
MINIDB_TEST(table_heap, insert_scan_count) {
    minidb::test::TempFile file("minidb_heap_basic.mdb");
    auto opened = DiskManager::open(file.path(), true);
    CHECK_TRUE(opened.ok());
    DiskManager& disk = *opened.value();
    BufferPoolManager pool(disk, 8);
    TableHeap heap(pool);

    CHECK_EQ(heap.first_page_id(), minidb::kInvalidPageId);
    auto rid = heap.insert_tuple(make_tuple(1, 20));
    CHECK_TRUE(rid.ok());
    CHECK_TRUE(heap.first_page_id() != minidb::kInvalidPageId);

    CHECK_TRUE(heap.insert_tuple(make_tuple(2, 20)).ok());
    CHECK_TRUE(heap.insert_tuple(make_tuple(3, 20)).ok());

    auto scan = heap.scan();
    CHECK_TRUE(scan.ok());
    CHECK_EQ(scan.value().tuples.size(), std::size_t{3});
    CHECK_EQ(scan.value().tuples[0].data[0], std::uint8_t{1});
    CHECK_EQ(scan.value().tuples[2].data[0], std::uint8_t{3});
    CHECK_TRUE(scan.value().pages_read >= 1);

    auto count = heap.count_rows();
    CHECK_TRUE(count.ok());
    CHECK_EQ(count.value(), std::uint64_t{3});
}

/// Много кортежей переходят на несколько страниц.
MINIDB_TEST(table_heap, spans_multiple_pages) {
    minidb::test::TempFile file("minidb_heap_pages.mdb");
    auto opened = DiskManager::open(file.path(), true);
    CHECK_TRUE(opened.ok());
    DiskManager& disk = *opened.value();
    BufferPoolManager pool(disk, 8);
    TableHeap heap(pool);

    for (int i = 0; i < 100; ++i) {
        CHECK_TRUE(heap.insert_tuple(make_tuple(static_cast<std::uint8_t>(i), 100)).ok());
    }

    auto scan = heap.scan();
    CHECK_TRUE(scan.ok());
    CHECK_EQ(scan.value().tuples.size(), std::size_t{100});
    CHECK_TRUE(scan.value().pages_read > 1);
}
