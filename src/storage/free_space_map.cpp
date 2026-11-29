// MiniDB — реализация карты свободного места
//
//  Простой std::map по номеру страницы: поиск идёт в порядке страниц,
//  поэтому вставка заполняет ранние страницы раньше поздних.

#include "minidb/storage/free_space_map.hpp"

namespace minidb {

/// Записать свободное место страницы.
void FreeSpaceMap::set(std::uint32_t page_id, std::size_t free_bytes) {
    entries_[page_id] = free_bytes;
}

/// Убрать страницу.
void FreeSpaceMap::erase(std::uint32_t page_id) {
    entries_.erase(page_id);
}

/// Найти страницу с достаточным местом.
std::optional<std::uint32_t> FreeSpaceMap::find(std::size_t needed) const {
    for (const auto& [page_id, free_bytes] : entries_) {
        if (free_bytes >= needed) {
            return page_id;
        }
    }
    return std::nullopt;
}

/// Суммарное свободное место.
std::size_t FreeSpaceMap::total_free() const noexcept {
    std::size_t total = 0;
    for (const auto& entry : entries_) {
        total += entry.second;
    }
    return total;
}

}  // namespace minidb
