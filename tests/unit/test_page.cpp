// ============================================================================
//  Тесты: страница и slotted-страница
//
//  Проверяют инициализацию заголовка, вставку и чтение кортежей, удаление,
//  компактизацию, переиспользование места и ошибку PageFull.
// ============================================================================

#include "framework.hpp"

#include "minidb/common/status.hpp"
#include "minidb/storage/page.hpp"
#include "minidb/storage/slotted_page.hpp"

#include <cstdint>
#include <vector>

using minidb::Page;
using minidb::PageType;
using minidb::SlottedPage;
using minidb::StatusCode;

/// Инициализация заголовка страницы.
MINIDB_TEST(page, init_header) {
    Page page;
    SlottedPage slotted(page);
    slotted.init(PageType::TableData, 7);

    CHECK_EQ(page.page_id(), std::uint32_t{7});
    CHECK_EQ(static_cast<int>(page.type()), static_cast<int>(PageType::TableData));
    CHECK_EQ(page.nslots(), std::uint16_t{0});
    CHECK_EQ(slotted.slot_count(), std::uint16_t{0});
    CHECK_EQ(page.next_page_id(), minidb::kInvalidPageId);
    CHECK_TRUE(slotted.free_space() > 4000);
}

/// Вставка и чтение кортежа.
MINIDB_TEST(page, insert_and_read) {
    Page page;
    SlottedPage slotted(page);
    slotted.init(PageType::TableData, 1);

    const std::vector<std::uint8_t> data{1, 2, 3, 4, 5};
    std::uint16_t slot = 0;
    CHECK_TRUE(slotted.insert_tuple(data, slot).ok());
    CHECK_EQ(slot, std::uint16_t{0});
    CHECK_EQ(slotted.slot_count(), std::uint16_t{1});

    auto read = slotted.get_tuple(slot);
    CHECK_TRUE(read.ok());
    CHECK_EQ(read.value().size(), data.size());
    CHECK_EQ(read.value()[0], std::uint8_t{1});
    CHECK_EQ(read.value()[4], std::uint8_t{5});
}

/// Удаление и компактизация.
MINIDB_TEST(page, delete_and_compact) {
    Page page;
    SlottedPage slotted(page);
    slotted.init(PageType::TableData, 1);

    std::uint16_t slot = 0;
    CHECK_TRUE(slotted.insert_tuple(std::vector<std::uint8_t>{10, 11}, slot).ok());
    CHECK_TRUE(slotted.insert_tuple(std::vector<std::uint8_t>{20, 21}, slot).ok());
    CHECK_TRUE(slotted.insert_tuple(std::vector<std::uint8_t>{30, 31}, slot).ok());

    CHECK_TRUE(slotted.delete_tuple(1).ok());
    CHECK_TRUE(slotted.is_deleted(1));
    CHECK_FALSE(slotted.get_tuple(1).ok());

    slotted.compact();
    auto first = slotted.get_tuple(0);
    auto third = slotted.get_tuple(2);
    CHECK_TRUE(first.ok());
    CHECK_TRUE(third.ok());
    CHECK_EQ(first.value()[0], std::uint8_t{10});
    CHECK_EQ(third.value()[0], std::uint8_t{30});
}

/// Слишком большой кортеж не помещается в страницу.
MINIDB_TEST(page, tuple_too_large) {
    Page page;
    SlottedPage slotted(page);
    slotted.init(PageType::TableData, 1);

    std::vector<std::uint8_t> huge(minidb::kPageSize, 0);
    std::uint16_t slot = 0;
    const auto status = slotted.insert_tuple(huge, slot);
    CHECK_FALSE(status.ok());
    CHECK_EQ(status.code(), StatusCode::PageFull);
}

/// Страница заполняется до PageFull.
MINIDB_TEST(page, page_becomes_full) {
    Page page;
    SlottedPage slotted(page);
    slotted.init(PageType::TableData, 1);

    std::vector<std::uint8_t> data(100, 7);
    std::uint16_t slot = 0;
    int inserted = 0;
    while (slotted.insert_tuple(data, slot).ok()) {
        ++inserted;
        CHECK(inserted < 1000);
    }
    CHECK_TRUE(inserted > 0);
    CHECK_TRUE(slotted.free_space() < 100 + minidb::kSlotSize);
}

/// Чтение несуществующего слота — ошибка.
MINIDB_TEST(page, read_missing_slot) {
    Page page;
    SlottedPage slotted(page);
    slotted.init(PageType::TableData, 1);

    const auto result = slotted.get_tuple(5);
    CHECK_FALSE(result.ok());
    CHECK_EQ(result.status().code(), StatusCode::PageNotFound);
}
