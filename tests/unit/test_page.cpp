// ============================================================================
//  Тесты: страница и slotted-страница
//
//  Проверяют вставку и чтение кортежа.
// ============================================================================

#include "framework.hpp"

#include "minidb/storage/page.hpp"
#include "minidb/storage/slotted_page.hpp"

#include <cstdint>
#include <vector>

using minidb::Page;
using minidb::PageType;
using minidb::SlottedPage;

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
