// MiniDB — кодирование кортежа по схеме
//
//  Кортеж = null-битмап + значения колонок. Числа фиксированного размера
//  идут подряд, VARCHAR — как uint32-длина и байты. Кодирование и
//  декодирование всегда используют схему таблицы, поэтому формат стабилен.

#pragma once

#include "minidb/catalog/schema.hpp"
#include "minidb/common/result.hpp"
#include "minidb/common/value.hpp"

#include <cstdint>
#include <span>
#include <vector>

namespace minidb {

/// Преобразование строки таблицы в байты и обратно.
class TupleCodec {
public:
    /// Закодировать значения в кортеж; значения приводятся к типам колонок.
    [[nodiscard]] static Result<std::vector<std::uint8_t>> encode(
        const Schema& schema, std::span<const Value> values);

    /// Декодировать кортеж в значения по схеме.
    [[nodiscard]] static Result<std::vector<Value>> decode(
        const Schema& schema, std::span<const std::uint8_t> tuple);

    /// Размер null-битмапа для схемы.
    [[nodiscard]] static std::size_t null_bitmap_size(const Schema& schema) noexcept;
};

}  // namespace minidb
