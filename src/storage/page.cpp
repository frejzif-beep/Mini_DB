// MiniDB — реализация доступа к заголовку страницы
//
//  Тонкие геттеры и сеттеры поверх little-endian байтов Page. Никакой
//  логики хранения здесь нет: этим занимаются SlottedPage и каталог.

#include "minidb/storage/page.hpp"

#include "minidb/common/byte_io.hpp"

namespace minidb {

/// Номер страницы.
std::uint32_t Page::page_id() const noexcept {
    return load_u32(data_.data() + page_offsets::kPageId);
}

/// Задать номер страницы.
void Page::set_page_id(std::uint32_t page_id) noexcept {
    store_u32(data_.data() + page_offsets::kPageId, page_id);
}

/// LSN страницы.
std::uint64_t Page::lsn() const noexcept {
    return load_u64(data_.data() + page_offsets::kLsn);
}

/// Задать LSN.
void Page::set_lsn(std::uint64_t lsn) noexcept {
    store_u64(data_.data() + page_offsets::kLsn, lsn);
}

/// Тип страницы.
PageType Page::type() const noexcept {
    return static_cast<PageType>(data_[page_offsets::kType]);
}

/// Задать тип страницы.
void Page::set_type(PageType type) noexcept {
    data_[page_offsets::kType] = static_cast<std::uint8_t>(type);
}

/// Число слотов.
std::uint16_t Page::nslots() const noexcept {
    return load_u16(data_.data() + page_offsets::kNslots);
}

/// Задать число слотов.
void Page::set_nslots(std::uint16_t nslots) noexcept {
    store_u16(data_.data() + page_offsets::kNslots, nslots);
}

/// Указатель свободного места.
std::uint16_t Page::free_ptr() const noexcept {
    return load_u16(data_.data() + page_offsets::kFreePtr);
}

/// Задать указатель свободного места.
void Page::set_free_ptr(std::uint16_t free_ptr) noexcept {
    store_u16(data_.data() + page_offsets::kFreePtr, free_ptr);
}

/// Служебные флаги.
std::uint16_t Page::flags() const noexcept {
    return load_u16(data_.data() + page_offsets::kFlags);
}

/// Задать служебные флаги.
void Page::set_flags(std::uint16_t flags) noexcept {
    store_u16(data_.data() + page_offsets::kFlags, flags);
}

/// Номер следующей страницы.
std::uint32_t Page::next_page_id() const noexcept {
    return load_u32(data_.data() + page_offsets::kNextPageId);
}

/// Задать следующую страницу.
void Page::set_next_page_id(std::uint32_t next_page_id) noexcept {
    store_u32(data_.data() + page_offsets::kNextPageId, next_page_id);
}

/// Сохранённый checksum.
std::uint32_t Page::checksum() const noexcept {
    return load_u32(data_.data() + page_offsets::kChecksum);
}

/// Записать checksum.
void Page::set_checksum(std::uint32_t checksum) noexcept {
    store_u32(data_.data() + page_offsets::kChecksum, checksum);
}

}  // namespace minidb
