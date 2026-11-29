// ============================================================================
//  Тесты: DiskManager
//
//  Проверяют создание файла, заголовок БД, аллокацию и чтение/запись
//  страниц, сохранение корня каталога, повторное открытие и обнаружение
//  повреждённой страницы по checksum.
// ============================================================================

#include "framework.hpp"
#include "test_utils.hpp"

#include "minidb/common/status.hpp"
#include "minidb/storage/disk_manager.hpp"

#include <cstdio>
#include <cstring>
#include <memory>

using minidb::DiskManager;
using minidb::Page;
using minidb::PageType;
using minidb::StatusCode;

/// Создание, запись, чтение и повторное открытие.
MINIDB_TEST(disk, create_write_reopen) {
    minidb::test::TempFile file("minidb_disk_basic.mdb");

    {
        auto opened = DiskManager::open(file.path(), true);
        CHECK_TRUE(opened.ok());
        DiskManager& disk = *opened.value();
        CHECK_EQ(disk.page_count(), std::uint32_t{1});

        auto page_id = disk.allocate_page();
        CHECK_TRUE(page_id.ok());
        CHECK_EQ(page_id.value(), std::uint32_t{1});
        CHECK_EQ(disk.page_count(), std::uint32_t{2});

        Page page;
        page.set_page_id(page_id.value());
        page.set_type(PageType::TableData);
        std::memcpy(page.data() + 100, "hello", 5);
        CHECK_TRUE(disk.write_page(page_id.value(), page).ok());
        CHECK_TRUE(disk.set_catalog_root_page_id(page_id.value()).ok());
        CHECK_TRUE(disk.flush().ok());
    }

    {
        auto opened = DiskManager::open(file.path(), false);
        CHECK_TRUE(opened.ok());
        DiskManager& disk = *opened.value();
        CHECK_EQ(disk.page_count(), std::uint32_t{2});
        CHECK_EQ(disk.catalog_root_page_id(), std::uint32_t{1});

        Page page;
        CHECK_TRUE(disk.read_page(1, page).ok());
        CHECK_EQ(page.page_id(), std::uint32_t{1});
        CHECK_EQ(std::memcmp(page.data() + 100, "hello", 5), 0);
    }
}

/// --create не открывает существующий файл.
MINIDB_TEST(disk, create_existing_fails) {
    minidb::test::TempFile file("minidb_disk_exists.mdb");
    {
        auto created = DiskManager::open(file.path(), true);
        CHECK_TRUE(created.ok());
    }

    auto again = DiskManager::open(file.path(), true);
    CHECK_FALSE(again.ok());
    CHECK_EQ(again.status().code(), StatusCode::FileExists);
}

/// Чтение страницы вне файла — PageNotFound.
MINIDB_TEST(disk, read_out_of_range) {
    minidb::test::TempFile file("minidb_disk_range.mdb");
    auto opened = DiskManager::open(file.path(), true);
    CHECK_TRUE(opened.ok());

    Page page;
    const auto status = opened.value()->read_page(99, page);
    CHECK_FALSE(status.ok());
    CHECK_EQ(status.code(), StatusCode::PageNotFound);
}

/// Повреждённая страница обнаруживается по checksum.
MINIDB_TEST(disk, corrupted_page_detected) {
    minidb::test::TempFile file("minidb_disk_corrupt.mdb");

    {
        auto opened = DiskManager::open(file.path(), true);
        CHECK_TRUE(opened.ok());
        auto page_id = opened.value()->allocate_page();
        CHECK_TRUE(page_id.ok());
        Page page;
        page.set_page_id(page_id.value());
        page.set_type(PageType::TableData);
        CHECK_TRUE(opened.value()->write_page(page_id.value(), page).ok());
        CHECK_TRUE(opened.value()->flush().ok());
    }

    // Испортить байт в области данных страницы 1.
    std::FILE* raw = std::fopen(file.path().c_str(), "r+b");
    CHECK(raw != nullptr);
    CHECK_EQ(std::fseek(raw, static_cast<long>(minidb::kPageSize + 200), SEEK_SET), 0);
    const std::uint8_t bad = 0xAB;
    CHECK_EQ(std::fwrite(&bad, 1, 1, raw), std::size_t{1});
    std::fclose(raw);

    auto opened = DiskManager::open(file.path(), false);
    CHECK_TRUE(opened.ok());
    Page page;
    const auto status = opened.value()->read_page(1, page);
    CHECK_FALSE(status.ok());
    CHECK_EQ(status.code(), StatusCode::FileCorrupted);
}
