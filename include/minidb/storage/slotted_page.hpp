// MiniDB — slotted-страница с кортежами
//
//  Раскладка: заголовок 32 Б, массив слотов растёт вправо, кортежи — влево.
//  Слот хранит смещение, размер и флаг удаления. Страница умеет вставлять,
//  читать и удалять кортеж, а также компактизировать свободное место.

#pragma once

#include "minidb/common/result.hpp"
#include "minidb/storage/page.hpp"

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace minidb {

/// Обёртка над Page для хранения кортежей.
class SlottedPage {
public:
    /// Работать с готовой страницей.
    explicit SlottedPage(Page& page) : page_(page) {}

    /// Инициализировать пустую страницу нужного типа.
    void init(PageType type = PageType::TableData, std::uint32_t page_id = kInvalidPageId);

    /// Вставить кортеж; вернуть номер слота. PageFull, если места нет.
    [[nodiscard]] Status insert_tuple(std::span<const std::uint8_t> tuple, std::uint16_t& slot);

    /// Прочитать кортеж по номеру слота.
    [[nodiscard]] Result<std::vector<std::uint8_t>> get_tuple(std::uint16_t slot) const;

    /// Пометить кортеж удалённым.
    [[nodiscard]] Status delete_tuple(std::uint16_t slot);

    /// Удалён ли слот.
    [[nodiscard]] bool is_deleted(std::uint16_t slot) const;

    /// Число слотов (включая удалённые).
    [[nodiscard]] std::uint16_t slot_count() const noexcept { return page_.nslots(); }

    /// Сколько байтов ещё может занять новый кортеж (с учётом нового слота).
    [[nodiscard]] std::size_t free_space() const noexcept;

    /// Свободные байты между слотами и кортежами без учёта нового слота.
    [[nodiscard]] std::size_t free_bytes() const noexcept;

    /// Перепаковать кортежи, убрав дыры от удалённых записей.
    void compact();

    /// Страница, с которой работает обёртка.
    [[nodiscard]] Page& page() noexcept { return page_; }

    /// Страница только для чтения.
    [[nodiscard]] const Page& page() const noexcept { return page_; }

private:
    /// Смещение слота в массиве слотов.
    [[nodiscard]] static std::size_t slot_offset(std::uint16_t slot) noexcept {
        return kPageHeaderSize + static_cast<std::size_t>(slot) * kSlotSize;
    }

    /// Смещение кортежа, записанное в слоте.
    [[nodiscard]] std::uint16_t tuple_offset(std::uint16_t slot) const noexcept;

    /// Размер кортежа, записанный в слоте.
    [[nodiscard]] std::uint16_t tuple_size(std::uint16_t slot) const noexcept;

    /// Флаги слота.
    [[nodiscard]] std::uint16_t slot_flags(std::uint16_t slot) const noexcept;

    /// Записать смещение, размер и флаги слота.
    void set_slot(std::uint16_t slot, std::uint16_t offset, std::uint16_t size,
                  std::uint16_t flags) noexcept;

    Page& page_;
};

}  // namespace minidb
