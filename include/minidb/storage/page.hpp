// MiniDB — страница файла БД
//
//  Фиксированный блок 4096 байт с общим заголовком: номер страницы, LSN,
//  тип, число слотов, указатель свободного места, ссылка на следующую
//  страницу и checksum. Поверх Page работают SlottedPage и каталог.

#pragma once

#include "minidb/common/constants.hpp"

#include <array>
#include <cstddef>
#include <cstdint>

namespace minidb {

/// Тип страницы в файле БД.
enum class PageType : std::uint8_t {
    Invalid = 0,
    Header = 1,     ///< страница 0 с заголовком файла
    Catalog = 2,    ///< страница с сериализованным каталогом
    TableData = 3,  ///< slotted-страница с кортежами таблицы
    Index = 4,      ///< зарезервировано под B+Tree (этап 5)
};

/// Смещения полей в общем заголовке страницы.
namespace page_offsets {
inline constexpr std::size_t kPageId = 0;
inline constexpr std::size_t kLsn = 4;
inline constexpr std::size_t kType = 12;
inline constexpr std::size_t kNslots = 13;
inline constexpr std::size_t kFreePtr = 15;
inline constexpr std::size_t kFlags = 17;
inline constexpr std::size_t kNextPageId = 19;
inline constexpr std::size_t kChecksum = 23;
}  // namespace page_offsets

/// Одна страница файла БД.
class Page {
public:
    /// Создать нулевую страницу.
    Page() { zero(); }

    /// Очистить все байты страницы.
    void zero() noexcept { data_.fill(0); }

    /// Байты страницы для чтения/записи.
    [[nodiscard]] std::uint8_t* data() noexcept { return data_.data(); }

    /// Байты страницы только для чтения.
    [[nodiscard]] const std::uint8_t* data() const noexcept { return data_.data(); }

    /// Номер страницы.
    [[nodiscard]] std::uint32_t page_id() const noexcept;

    /// Задать номер страницы.
    void set_page_id(std::uint32_t page_id) noexcept;

    /// LSN последней записи журнала (этап 7).
    [[nodiscard]] std::uint64_t lsn() const noexcept;

    /// Задать LSN.
    void set_lsn(std::uint64_t lsn) noexcept;

    /// Тип страницы.
    [[nodiscard]] PageType type() const noexcept;

    /// Задать тип страницы.
    void set_type(PageType type) noexcept;

    /// Число слотов slotted-страницы.
    [[nodiscard]] std::uint16_t nslots() const noexcept;

    /// Задать число слотов.
    void set_nslots(std::uint16_t nslots) noexcept;

    /// Указатель начала области кортежей.
    [[nodiscard]] std::uint16_t free_ptr() const noexcept;

    /// Задать указатель начала области кортежей.
    void set_free_ptr(std::uint16_t free_ptr) noexcept;

    /// Служебные флаги страницы.
    [[nodiscard]] std::uint16_t flags() const noexcept;

    /// Задать служебные флаги.
    void set_flags(std::uint16_t flags) noexcept;

    /// Номер следующей страницы цепочки (kInvalidPageId, если нет).
    [[nodiscard]] std::uint32_t next_page_id() const noexcept;

    /// Задать следующую страницу цепочки.
    void set_next_page_id(std::uint32_t next_page_id) noexcept;

    /// Сохранённый checksum.
    [[nodiscard]] std::uint32_t checksum() const noexcept;

    /// Записать checksum.
    void set_checksum(std::uint32_t checksum) noexcept;

private:
    std::array<std::uint8_t, kPageSize> data_{};
};

}  // namespace minidb
