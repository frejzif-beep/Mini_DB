// MiniDB — реализация CRC32
//
//  Таблица полинома 0xEDB88320 строится один раз, затем байты страницы
//  прогоняются через неё. Для страницы поле checksum временно считается
//  нулевым, чтобы запись и проверка давали одинаковый результат.

#include "minidb/storage/checksum.hpp"

#include "minidb/common/byte_io.hpp"
#include "minidb/common/constants.hpp"

#include <array>
#include <vector>

namespace minidb {
namespace {

/// Таблица CRC32, вычисляемая при первом обращении.
const std::array<std::uint32_t, 256>& crc_table() {
    static const std::array<std::uint32_t, 256> table = [] {
        std::array<std::uint32_t, 256> result{};
        for (std::uint32_t i = 0; i < 256; ++i) {
            std::uint32_t value = i;
            for (int bit = 0; bit < 8; ++bit) {
                value = (value & 1u) != 0 ? (value >> 1) ^ 0xEDB88320u : value >> 1;
            }
            result[i] = value;
        }
        return result;
    }();
    return table;
}

}  // namespace

/// CRC32 по диапазону байтов.
std::uint32_t crc32(std::span<const std::uint8_t> data) noexcept {
    const auto& table = crc_table();
    std::uint32_t crc = 0xFFFFFFFFu;
    for (const std::uint8_t byte : data) {
        crc = table[(crc ^ byte) & 0xFFu] ^ (crc >> 8);
    }
    return crc ^ 0xFFFFFFFFu;
}

/// CRC32 страницы с обнулённым полем checksum.
std::uint32_t page_checksum(std::span<const std::uint8_t> page_bytes) noexcept {
    std::vector<std::uint8_t> copy(page_bytes.begin(), page_bytes.end());
    if (copy.size() >= kPageChecksumOffset + 4) {
        store_u32(copy.data() + kPageChecksumOffset, 0);
    }
    return crc32(copy);
}

}  // namespace minidb
