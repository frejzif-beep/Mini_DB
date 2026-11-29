// MiniDB — реализация кодирования кортежей
//
//  Null-битмап отмечает NULL-колонки; для них байты не пишутся. Остальные
//  значения кодируются little-endian: INT (4), BIGINT/DOUBLE (8), BOOL (1),
//  VARCHAR (uint32 длина + байты). При ошибке возвращается Status.

#include "minidb/storage/tuple_codec.hpp"

#include "minidb/common/byte_io.hpp"
#include "minidb/common/string_utils.hpp"

#include <bit>
#include <cstring>
#include <format>

namespace minidb {
namespace {

/// Выставить бит NULL для колонки.
void set_null_bit(std::vector<std::uint8_t>& bitmap, std::size_t index) {
    bitmap[index / 8] |= static_cast<std::uint8_t>(1u << (index % 8));
}

/// Проверить бит NULL для колонки.
bool null_bit(std::span<const std::uint8_t> bitmap, std::size_t index) {
    return (bitmap[index / 8] & static_cast<std::uint8_t>(1u << (index % 8))) != 0;
}

}  // namespace

/// Размер null-битмапа.
std::size_t TupleCodec::null_bitmap_size(const Schema& schema) noexcept {
    return (schema.size() + 7) / 8;
}

/// Закодировать значения в кортеж.
Result<std::vector<std::uint8_t>> TupleCodec::encode(const Schema& schema,
                                                     std::span<const Value> values) {
    if (values.size() != schema.size()) {
        return Status::error(StatusCode::InvalidArgument,
                             std::format("ожидалось {} значений, получено {}", schema.size(),
                                         values.size()));
    }

    std::vector<std::uint8_t> bitmap(null_bitmap_size(schema), 0);
    ByteWriter body;

    for (std::size_t i = 0; i < schema.size(); ++i) {
        const Column& column = schema.at(i);
        const Value& value = values[i];

        if (value.is_null()) {
            if (!column.accepts_null()) {
                return Status::error(
                    StatusCode::NullConstraintViolation,
                    std::format("колонка \"{}\" не может быть NULL", column.name));
            }
            set_null_bit(bitmap, i);
            continue;
        }

        auto cast = value.cast_to(column.type);
        if (!cast.ok()) {
            return Status::error(
                StatusCode::TypeMismatch,
                std::format("колонка \"{}\": {}", column.name, cast.status().message()));
        }
        const Value& stored = cast.value();

        switch (column.type) {
            case TypeId::Int:
                body.u32(static_cast<std::uint32_t>(stored.as_int()));
                break;
            case TypeId::BigInt:
                body.u64(static_cast<std::uint64_t>(stored.as_bigint()));
                break;
            case TypeId::Double:
                body.u64(std::bit_cast<std::uint64_t>(stored.as_double()));
                break;
            case TypeId::Bool:
                body.u8(stored.as_bool() ? 1 : 0);
                break;
            case TypeId::Varchar: {
                const std::string& text = stored.as_varchar();
                if (utf8_length(text) > column.varchar_length) {
                    return Status::error(
                        StatusCode::ConstraintViolation,
                        std::format("значение колонки \"{}\" длиннее VARCHAR({})", column.name,
                                    column.varchar_length));
                }
                body.u32(static_cast<std::uint32_t>(text.size()));
                body.bytes(std::span<const std::uint8_t>(
                    reinterpret_cast<const std::uint8_t*>(text.data()), text.size()));
                break;
            }
            case TypeId::Invalid:
                return Status::error(StatusCode::Internal,
                                     "колонка имеет недопустимый тип");
        }
    }

    std::vector<std::uint8_t> result;
    result.reserve(bitmap.size() + body.size());
    result.insert(result.end(), bitmap.begin(), bitmap.end());
    const std::vector<std::uint8_t>& payload = body.data();
    result.insert(result.end(), payload.begin(), payload.end());
    return result;
}

/// Декодировать кортеж в значения.
Result<std::vector<Value>> TupleCodec::decode(const Schema& schema,
                                              std::span<const std::uint8_t> tuple) {
    const std::size_t bitmap_size = null_bitmap_size(schema);
    if (tuple.size() < bitmap_size) {
        return Status::error(StatusCode::FileCorrupted, "кортеж короче null-битмапа");
    }

    const std::span<const std::uint8_t> bitmap = tuple.subspan(0, bitmap_size);
    ByteReader reader(tuple.subspan(bitmap_size));

    std::vector<Value> values;
    values.reserve(schema.size());

    for (std::size_t i = 0; i < schema.size(); ++i) {
        const Column& column = schema.at(i);
        if (null_bit(bitmap, i)) {
            values.push_back(Value::null());
            continue;
        }

        switch (column.type) {
            case TypeId::Int: {
                std::uint32_t raw = 0;
                if (!reader.u32(raw)) {
                    return Status::error(StatusCode::FileCorrupted,
                                         "кортеж обрывается на INT");
                }
                values.push_back(Value::make_int(static_cast<std::int32_t>(raw)));
                break;
            }
            case TypeId::BigInt: {
                std::uint64_t raw = 0;
                if (!reader.u64(raw)) {
                    return Status::error(StatusCode::FileCorrupted,
                                         "кортеж обрывается на BIGINT");
                }
                values.push_back(Value::make_bigint(static_cast<std::int64_t>(raw)));
                break;
            }
            case TypeId::Double: {
                std::uint64_t raw = 0;
                if (!reader.u64(raw)) {
                    return Status::error(StatusCode::FileCorrupted,
                                         "кортеж обрывается на DOUBLE");
                }
                values.push_back(Value::make_double(std::bit_cast<double>(raw)));
                break;
            }
            case TypeId::Bool: {
                std::uint8_t raw = 0;
                if (!reader.u8(raw)) {
                    return Status::error(StatusCode::FileCorrupted,
                                         "кортеж обрывается на BOOL");
                }
                values.push_back(Value::make_bool(raw != 0));
                break;
            }
            case TypeId::Varchar: {
                std::uint32_t length = 0;
                if (!reader.u32(length)) {
                    return Status::error(StatusCode::FileCorrupted,
                                         "кортеж обрывается на длине VARCHAR");
                }
                std::span<const std::uint8_t> text;
                if (!reader.bytes(length, text)) {
                    return Status::error(StatusCode::FileCorrupted,
                                         "кортеж обрывается на значении VARCHAR");
                }
                values.push_back(Value::make_varchar(std::string_view(
                    reinterpret_cast<const char*>(text.data()), text.size())));
                break;
            }
            case TypeId::Invalid:
                return Status::error(StatusCode::FileCorrupted,
                                     "в схеме колонка с недопустимым типом");
        }
    }

    return values;
}

}  // namespace minidb
