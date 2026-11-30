// MiniDB — реализация heap таблицы
//
//  Вставка ищет страницу через FreeSpaceMap, при отсутствии места выделяет
//  новую страницу и связывает её с предыдущей. Сканирование идёт по цепочке
//  next_page_id и читает живые слоты каждой slotted-страницы.

#include "minidb/storage/table_heap.hpp"

#include "minidb/storage/slotted_page.hpp"

#include <format>
#include <utility>

namespace minidb {
namespace {

/// Защита от зацикливания при повреждённой цепочке страниц.
constexpr std::uint64_t kMaxPagesToVisit = 10'000'000;

}  // namespace

/// Создать heap и при необходимости восстановить карту места.
TableHeap::TableHeap(BufferPoolManager& buffer_pool, std::uint32_t first_page_id)
    : buffer_pool_(buffer_pool), first_page_id_(first_page_id) {
    if (first_page_id_ != kInvalidPageId) {
        init_status_ = rebuild();
    }
}

/// Перестроить карту свободного места по цепочке страниц.
Status TableHeap::rebuild() {
    free_space_.clear();
    last_page_id_ = kInvalidPageId;

    std::uint32_t current = first_page_id_;
    std::uint64_t visited = 0;
    while (current != kInvalidPageId) {
        if (++visited > kMaxPagesToVisit) {
            return Status::error(StatusCode::FileCorrupted,
                                 "цепочка страниц таблицы зациклена");
        }

        auto page = buffer_pool_.fetch_page(current);
        if (!page.ok()) {
            return page.status();
        }
        if (page.value()->type() != PageType::TableData) {
            (void)buffer_pool_.unpin_page(current, false);
            return Status::error(StatusCode::FileCorrupted,
                                 std::format("страница {} не является страницей данных", current));
        }

        SlottedPage slotted(*page.value());
        free_space_.set(current, slotted.free_space());
        last_page_id_ = current;
        const std::uint32_t next = page.value()->next_page_id();
        (void)buffer_pool_.unpin_page(current, false);
        current = next;
    }

    return Status::success();
}

/// Записать ссылку на следующую страницу.
Status TableHeap::link_page(std::uint32_t from, std::uint32_t to) {
    auto page = buffer_pool_.fetch_page(from);
    if (!page.ok()) {
        return page.status();
    }
    page.value()->set_next_page_id(to);
    return buffer_pool_.unpin_page(from, true);
}

/// Выделить и привязать новую страницу.
Result<std::uint32_t> TableHeap::allocate_new_page() {
    std::uint32_t page_id = kInvalidPageId;
    auto page = buffer_pool_.new_page(page_id);
    if (!page.ok()) {
        return page.status();
    }

    SlottedPage slotted(*page.value());
    slotted.init(PageType::TableData, page_id);

    if (first_page_id_ == kInvalidPageId) {
        first_page_id_ = page_id;
    } else if (last_page_id_ != kInvalidPageId) {
        const Status linked = link_page(last_page_id_, page_id);
        if (!linked.ok()) {
            (void)buffer_pool_.unpin_page(page_id, false);
            return linked;
        }
    }

    last_page_id_ = page_id;
    free_space_.set(page_id, slotted.free_space());
    const Status unpinned = buffer_pool_.unpin_page(page_id, true);
    if (!unpinned.ok()) {
        return unpinned;
    }
    return page_id;
}

/// Вставить кортеж.
Result<RID> TableHeap::insert_tuple(std::span<const std::uint8_t> tuple) {
    if (!init_status_.ok()) {
        return init_status_;
    }
    if (tuple.size() > kPageSize - kPageHeaderSize - kSlotSize) {
        return Status::error(StatusCode::PageFull,
                             std::format("кортеж размером {} байт не помещается в страницу",
                                         tuple.size()));
    }

    for (int attempt = 0; attempt < 3; ++attempt) {
        std::uint32_t page_id = kInvalidPageId;
        if (auto candidate = free_space_.find(tuple.size())) {
            page_id = *candidate;
        } else {
            auto allocated = allocate_new_page();
            if (!allocated.ok()) {
                return allocated.status();
            }
            page_id = allocated.value();
        }

        auto page = buffer_pool_.fetch_page(page_id);
        if (!page.ok()) {
            return page.status();
        }

        SlottedPage slotted(*page.value());
        std::uint16_t slot = 0;
        const Status inserted = slotted.insert_tuple(tuple, slot);
        if (inserted.ok()) {
            free_space_.set(page_id, slotted.free_space());
            const Status unpinned = buffer_pool_.unpin_page(page_id, true);
            if (!unpinned.ok()) {
                return unpinned;
            }
            return RID{page_id, slot};
        }

        free_space_.set(page_id, slotted.free_space());
        (void)buffer_pool_.unpin_page(page_id, false);
        if (inserted.code() != StatusCode::PageFull) {
            return inserted;
        }
        // Оценка в карте устарела или страница действительно заполнена.
        free_space_.erase(page_id);
    }

    return Status::error(StatusCode::PageFull,
                         std::format("не удалось найти место для кортежа размером {} байт",
                                     tuple.size()));
}

/// Удалить кортеж.
Status TableHeap::delete_tuple(RID rid) {
    if (!init_status_.ok()) {
        return init_status_;
    }
    auto page = buffer_pool_.fetch_page(rid.page_id);
    if (!page.ok()) {
        return page.status();
    }

    SlottedPage slotted(*page.value());
    const Status deleted = slotted.delete_tuple(rid.slot);
    if (!deleted.ok()) {
        (void)buffer_pool_.unpin_page(rid.page_id, false);
        return deleted;
    }

    slotted.compact();
    free_space_.set(rid.page_id, slotted.free_space());
    return buffer_pool_.unpin_page(rid.page_id, true);
}

/// Прочитать один кортеж по RID.
Result<std::vector<std::uint8_t>> TableHeap::get_tuple(RID rid) const {
    if (!init_status_.ok()) {
        return init_status_;
    }
    auto page = buffer_pool_.fetch_page(rid.page_id);
    if (!page.ok()) {
        return page.status();
    }
    if (page.value()->type() != PageType::TableData) {
        (void)buffer_pool_.unpin_page(rid.page_id, false);
        return Status::error(StatusCode::FileCorrupted,
                             std::format("страница {} не является страницей данных",
                                         rid.page_id));
    }

    SlottedPage slotted(*page.value());
    if (slotted.is_deleted(rid.slot)) {
        (void)buffer_pool_.unpin_page(rid.page_id, false);
        return Status::error(StatusCode::PageNotFound,
                             std::format("кортеж {}/{} удалён", rid.page_id, rid.slot));
    }
    auto tuple = slotted.get_tuple(rid.slot);
    (void)buffer_pool_.unpin_page(rid.page_id, false);
    return tuple;
}

/// Прочитать все живые кортежи.
Result<TableScan> TableHeap::scan() const {
    if (!init_status_.ok()) {
        return init_status_;
    }

    TableScan result;
    std::uint32_t current = first_page_id_;
    std::uint64_t visited = 0;
    while (current != kInvalidPageId) {
        if (++visited > kMaxPagesToVisit) {
            return Status::error(StatusCode::FileCorrupted,
                                 "цепочка страниц таблицы зациклена");
        }

        auto page = buffer_pool_.fetch_page(current);
        if (!page.ok()) {
            return page.status();
        }

        SlottedPage slotted(*page.value());
        const std::uint16_t slots = slotted.slot_count();
        for (std::uint16_t slot = 0; slot < slots; ++slot) {
            if (slotted.is_deleted(slot)) {
                continue;
            }
            auto tuple = slotted.get_tuple(slot);
            if (!tuple.ok()) {
                (void)buffer_pool_.unpin_page(current, false);
                return tuple.status();
            }
            result.tuples.push_back(StoredTuple{RID{current, slot}, std::move(tuple).value()});
        }

        ++result.pages_read;
        const std::uint32_t next = page.value()->next_page_id();
        (void)buffer_pool_.unpin_page(current, false);
        current = next;
    }

    return result;
}

/// Посчитать живые кортежи.
Result<std::uint64_t> TableHeap::count_rows() const {
    if (!init_status_.ok()) {
        return init_status_;
    }

    std::uint64_t count = 0;
    std::uint32_t current = first_page_id_;
    std::uint64_t visited = 0;
    while (current != kInvalidPageId) {
        if (++visited > kMaxPagesToVisit) {
            return Status::error(StatusCode::FileCorrupted,
                                 "цепочка страниц таблицы зациклена");
        }

        auto page = buffer_pool_.fetch_page(current);
        if (!page.ok()) {
            return page.status();
        }

        SlottedPage slotted(*page.value());
        const std::uint16_t slots = slotted.slot_count();
        for (std::uint16_t slot = 0; slot < slots; ++slot) {
            if (!slotted.is_deleted(slot)) {
                ++count;
            }
        }

        const std::uint32_t next = page.value()->next_page_id();
        (void)buffer_pool_.unpin_page(current, false);
        current = next;
    }

    return count;
}

/// Собрать номера всех страниц таблицы.
Result<std::vector<std::uint32_t>> TableHeap::page_ids() const {
    if (!init_status_.ok()) {
        return init_status_;
    }

    std::vector<std::uint32_t> ids;
    std::uint32_t current = first_page_id_;
    std::uint64_t visited = 0;
    while (current != kInvalidPageId) {
        if (++visited > kMaxPagesToVisit) {
            return Status::error(StatusCode::FileCorrupted,
                                 "цепочка страниц таблицы зациклена");
        }
        ids.push_back(current);

        auto page = buffer_pool_.fetch_page(current);
        if (!page.ok()) {
            return page.status();
        }
        const std::uint32_t next = page.value()->next_page_id();
        (void)buffer_pool_.unpin_page(current, false);
        current = next;
    }
    return ids;
}

/// Задать первую страницу и перестроить карту.
Status TableHeap::set_first_page_id(std::uint32_t page_id) {
    first_page_id_ = page_id;
    init_status_ = Status::success();
    if (page_id == kInvalidPageId) {
        free_space_.clear();
        last_page_id_ = kInvalidPageId;
        return Status::success();
    }
    init_status_ = rebuild();
    return init_status_;
}

}  // namespace minidb
