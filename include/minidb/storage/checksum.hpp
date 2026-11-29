// MiniDB — контроль целостности страниц (CRC32)
//
//  Стандартный CRC32 используется для поля checksum в заголовке страницы.
//  При записи страницы checksum считается по всем байтам, кроме самого поля
//  checksum; при чтении значение проверяется, чтобы заметить повреждение файла.

#pragma once

#include <cstdint>
#include <span>

namespace minidb {

/// CRC32 (IEEE 802.3) по диапазону байтов.
[[nodiscard]] std::uint32_t crc32(std::span<const std::uint8_t> data) noexcept;

/// CRC32 страницы с обнулённым полем checksum.
[[nodiscard]] std::uint32_t page_checksum(std::span<const std::uint8_t> page_bytes) noexcept;

}  // namespace minidb
