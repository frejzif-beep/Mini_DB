// MiniDB — карта свободного места страниц
//
//  Держит для каждой страницы таблицы оценку свободного места и умеет
//  быстро найти первую страницу, куда поместится кортеж заданного размера.
//  Карта не сохраняется на диск: при открытии таблицы она строится заново.

#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>

namespace minidb {

/// Отображение page_id -> свободные байты.
class FreeSpaceMap {
public:
    /// Записать/обновить свободное место страницы.
    void set(std::uint32_t page_id, std::size_t free_bytes);

    /// Убрать страницу из карты.
    void erase(std::uint32_t page_id);

    /// Очистить карту.
    void clear() noexcept { entries_.clear(); }

    /// Первая страница, где поместится `needed` байт.
    [[nodiscard]] std::optional<std::uint32_t> find(std::size_t needed) const;

    /// Число страниц в карте.
    [[nodiscard]] std::size_t size() const noexcept { return entries_.size(); }

    /// Суммарное свободное место.
    [[nodiscard]] std::size_t total_free() const noexcept;

private:
    std::map<std::uint32_t, std::size_t> entries_;
};

}  // namespace minidb
