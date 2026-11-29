// MiniDB — реализация slotted-страницы
//
//  Вставка кладёт кортеж в конец свободной области и добавляет слот.
//  При нехватке места выполняется компактизация: живые кортежи плотно
//  сдвигаются к концу страницы, удалённые слоты обнуляются.

#include "minidb/storage/slotted_page.hpp"

#include "minidb/common/byte_io.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <format>

namespace minidb {
namespace {

/// Слот свободен (кортеж удалён).
constexpr std::uint16_t kSlotDeleted = 0x0001;

}  // namespace

/// Инициализировать страницу под кортежи.
void SlottedPage::init(PageType type, std::uint32_t page_id) {
    page_.zero();
    page_.set_page_id(page_id);
    page_.set_type(type);
    page_.set_nslots(0);
    page_.set_free_ptr(static_cast<std::uint16_t>(kPageSize));
    page_.set_next_page_id(kInvalidPageId);
}

/// Свободные байты между слотами и кортежами.
std::size_t SlottedPage::free_bytes() const noexcept {
    const std::size_t slots_end = kPageHeaderSize + static_cast<std::size_t>(page_.nslots()) * kSlotSize;
    const std::size_t free_ptr = page_.free_ptr();
    if (free_ptr < slots_end) {
        return 0;
    }
    return free_ptr - slots_end;
}

/// Сколько байтов может занять новый кортеж.
std::size_t SlottedPage::free_space() const noexcept {
    const std::size_t available = free_bytes();
    return available > kSlotSize ? available - kSlotSize : 0;
}

/// Смещение кортежа в слоте.
std::uint16_t SlottedPage::tuple_offset(std::uint16_t slot) const noexcept {
    return load_u16(page_.data() + slot_offset(slot));
}

/// Размер кортежа в слоте.
std::uint16_t SlottedPage::tuple_size(std::uint16_t slot) const noexcept {
    return load_u16(page_.data() + slot_offset(slot) + 2);
}

/// Флаги слота.
std::uint16_t SlottedPage::slot_flags(std::uint16_t slot) const noexcept {
    return load_u16(page_.data() + slot_offset(slot) + 4);
}

/// Записать поля слота.
void SlottedPage::set_slot(std::uint16_t slot, std::uint16_t offset, std::uint16_t size,
                           std::uint16_t flags) noexcept {
    std::uint8_t* base = page_.data() + slot_offset(slot);
    store_u16(base, offset);
    store_u16(base + 2, size);
    store_u16(base + 4, flags);
}

/// Вставить кортеж.
Status SlottedPage::insert_tuple(std::span<const std::uint8_t> tuple, std::uint16_t& slot) {
    if (tuple.empty()) {
        return Status::error(StatusCode::InvalidArgument, "нельзя вставить пустой кортеж");
    }
    if (tuple.size() > kPageSize - kPageHeaderSize - kSlotSize) {
        return Status::error(StatusCode::PageFull,
                             std::format("кортеж размером {} байт не помещается в страницу",
                                         tuple.size()));
    }

    if (tuple.size() > free_space()) {
        compact();
        if (tuple.size() > free_space()) {
            return Status::error(StatusCode::PageFull,
                                 std::format("на странице нет {} байт для кортежа", tuple.size()));
        }
    }

    if (page_.nslots() == 0xFFFF) {
        return Status::error(StatusCode::PageFull, "исчерпан лимит слотов страницы");
    }

    const std::uint16_t new_slot = page_.nslots();
    const std::uint16_t new_free_ptr =
        static_cast<std::uint16_t>(page_.free_ptr() - tuple.size());
    const std::size_t slot_array_end =
        kPageHeaderSize + (static_cast<std::size_t>(new_slot) + 1) * kSlotSize;
    if (new_free_ptr < slot_array_end) {
        return Status::error(StatusCode::PageFull, "слоты и кортежи пересеклись");
    }

    std::memcpy(page_.data() + new_free_ptr, tuple.data(), tuple.size());
    set_slot(new_slot, new_free_ptr, static_cast<std::uint16_t>(tuple.size()), 0);
    page_.set_nslots(static_cast<std::uint16_t>(new_slot + 1));
    page_.set_free_ptr(new_free_ptr);
    slot = new_slot;
    return Status::success();
}

/// Прочитать кортеж по слоту.
Result<std::vector<std::uint8_t>> SlottedPage::get_tuple(std::uint16_t slot) const {
    if (slot >= page_.nslots()) {
        return Status::error(StatusCode::PageNotFound,
                             std::format("слот {} вне диапазона (всего {})", slot,
                                         page_.nslots()));
    }
    if (is_deleted(slot)) {
        return Status::error(StatusCode::PageNotFound,
                             std::format("слот {} помечен удалённым", slot));
    }

    const std::uint16_t offset = tuple_offset(slot);
    const std::uint16_t size = tuple_size(slot);
    if (offset < kPageHeaderSize || static_cast<std::size_t>(offset) + size > kPageSize) {
        return Status::error(StatusCode::FileCorrupted,
                             std::format("слот {} ссылается за пределы страницы", slot));
    }

    std::vector<std::uint8_t> tuple(size);
    std::memcpy(tuple.data(), page_.data() + offset, size);
    return tuple;
}

/// Пометить кортеж удалённым.
Status SlottedPage::delete_tuple(std::uint16_t slot) {
    if (slot >= page_.nslots()) {
        return Status::error(StatusCode::PageNotFound,
                             std::format("слот {} вне диапазона", slot));
    }
    if (is_deleted(slot)) {
        return Status::error(StatusCode::PageNotFound,
                             std::format("слот {} уже удалён", slot));
    }
    set_slot(slot, tuple_offset(slot), tuple_size(slot), kSlotDeleted);
    return Status::success();
}

/// Удалён ли слот.
bool SlottedPage::is_deleted(std::uint16_t slot) const {
    if (slot >= page_.nslots()) {
        return true;
    }
    return (slot_flags(slot) & kSlotDeleted) != 0;
}

/// Перепаковать кортежи.
void SlottedPage::compact() {
    std::array<std::uint8_t, kPageSize> temp{};
    std::size_t end = kPageSize;

    for (std::uint16_t slot = 0; slot < page_.nslots(); ++slot) {
        if (is_deleted(slot)) {
            set_slot(slot, 0, 0, kSlotDeleted);
            continue;
        }

        const std::uint16_t offset = tuple_offset(slot);
        const std::uint16_t size = tuple_size(slot);
        if (offset < kPageHeaderSize || static_cast<std::size_t>(offset) + size > kPageSize) {
            set_slot(slot, 0, 0, kSlotDeleted);
            continue;
        }

        end -= size;
        std::memcpy(temp.data() + end, page_.data() + offset, size);
        set_slot(slot, static_cast<std::uint16_t>(end), size, 0);
    }

    const std::size_t used = kPageSize - end;
    if (used > 0) {
        std::memcpy(page_.data() + end, temp.data() + end, used);
    }
    page_.set_free_ptr(static_cast<std::uint16_t>(end));
}

}  // namespace minidb
