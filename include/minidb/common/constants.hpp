// MiniDB — общие константы хранилища
//
//  Размер страницы, служебные смещения и «недействительный» номер страницы.
//  Эти значения описывают формат файла БД и используются всеми слоями
//  хранения: страницами, DiskManager, буферным пулом и каталогом.

#pragma once

#include <cstddef>
#include <cstdint>

namespace minidb {

/// Размер одной страницы файла БД в байтах.
inline constexpr std::size_t kPageSize = 4096;

/// Размер общего заголовка страницы.
inline constexpr std::size_t kPageHeaderSize = 32;

/// Размер одного слота slotted-страницы.
inline constexpr std::size_t kSlotSize = 6;

/// Значение «страницы нет» (нет следующей, нет первой и т. п.).
inline constexpr std::uint32_t kInvalidPageId = 0xFFFFFFFFu;

/// Смещение поля checksum в заголовке страницы.
inline constexpr std::size_t kPageChecksumOffset = 23;

}  // namespace minidb
