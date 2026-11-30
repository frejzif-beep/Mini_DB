// MiniDB — реализация каталога таблиц
//
//  Создание, поиск и удаление таблиц; имена сравниваются без учёта регистра,
//  при создании проверяются дубликаты и схема. Здесь же — сериализация
//  каталога для системных страниц и загрузка из них.

#include "minidb/catalog/catalog.hpp"

#include "minidb/common/byte_io.hpp"
#include "minidb/common/string_utils.hpp"

#include <algorithm>
#include <bit>
#include <format>
#include <span>
#include <utility>

namespace minidb {
namespace {

/// Магия сериализованного каталога ("MDBC").
constexpr std::uint32_t kCatalogMagic = 0x4D444243u;

/// Версия формата каталога: 2 добавила список индексов таблицы.
constexpr std::uint32_t kCatalogVersion = 2;

/// Флаги колонки в сериализованном виде.
constexpr std::uint8_t kFlagNotNull = 0x01;
constexpr std::uint8_t kFlagPrimary = 0x02;
constexpr std::uint8_t kFlagUnique = 0x04;
constexpr std::uint8_t kFlagDefault = 0x08;

/// Ошибка повреждённого каталога.
Status corrupted(std::string message) {
    return Status::error(StatusCode::FileCorrupted, std::move(message));
}

/// Записать значение (включая NULL) в каталог.
void write_value(ByteWriter& writer, const Value& value) {
    if (value.is_null()) {
        writer.u8(0);
        return;
    }
    switch (value.type()) {
        case TypeId::Int:
            writer.u8(1);
            writer.u32(static_cast<std::uint32_t>(value.as_int()));
            break;
        case TypeId::BigInt:
            writer.u8(2);
            writer.u64(static_cast<std::uint64_t>(value.as_bigint()));
            break;
        case TypeId::Double:
            writer.u8(3);
            writer.u64(std::bit_cast<std::uint64_t>(value.as_double()));
            break;
        case TypeId::Bool:
            writer.u8(4);
            writer.u8(value.as_bool() ? 1 : 0);
            break;
        case TypeId::Varchar:
            writer.u8(5);
            writer.string32(value.as_varchar());
            break;
        case TypeId::Invalid:
            writer.u8(0);
            break;
    }
}

/// Прочитать значение из каталога.
Status read_value(ByteReader& reader, Value& value) {
    std::uint8_t tag = 0;
    if (!reader.u8(tag)) {
        return corrupted("каталог обрывается на значении DEFAULT");
    }
    switch (tag) {
        case 0:
            value = Value::null();
            return Status::success();
        case 1: {
            std::uint32_t raw = 0;
            if (!reader.u32(raw)) {
                return corrupted("каталог обрывается на INT");
            }
            value = Value::make_int(static_cast<std::int32_t>(raw));
            return Status::success();
        }
        case 2: {
            std::uint64_t raw = 0;
            if (!reader.u64(raw)) {
                return corrupted("каталог обрывается на BIGINT");
            }
            value = Value::make_bigint(static_cast<std::int64_t>(raw));
            return Status::success();
        }
        case 3: {
            std::uint64_t raw = 0;
            if (!reader.u64(raw)) {
                return corrupted("каталог обрывается на DOUBLE");
            }
            value = Value::make_double(std::bit_cast<double>(raw));
            return Status::success();
        }
        case 4: {
            std::uint8_t raw = 0;
            if (!reader.u8(raw)) {
                return corrupted("каталог обрывается на BOOL");
            }
            value = Value::make_bool(raw != 0);
            return Status::success();
        }
        case 5: {
            std::string text;
            if (!reader.string32(text)) {
                return corrupted("каталог обрывается на VARCHAR");
            }
            value = Value::make_varchar(std::move(text));
            return Status::success();
        }
        default:
            return corrupted(std::format("неизвестный тег значения DEFAULT: {}", tag));
    }
}

}  // namespace

/// Создать таблицу.
Status Catalog::create_table(std::string name, Schema schema) {
    const std::string trimmed = trim_copy(name);
    if (trimmed.empty()) {
        return Status::error(StatusCode::InvalidArgument,
                             "имя таблицы не может быть пустым");
    }

    if (find_index(trimmed).has_value()) {
        return Status::error(StatusCode::TableAlreadyExists,
                             std::format("таблица \"{}\" уже существует", trimmed));
    }

    Status validation = schema.validate();
    if (!validation.ok()) {
        return validation;
    }

    tables_.push_back(TableInfo{trimmed, std::move(schema), kInvalidPageId, {}});
    return Status::success();
}

/// Удалить таблицу по имени.
Status Catalog::drop_table(std::string_view name) {
    const auto index = find_index(name);
    if (!index.has_value()) {
        return Status::error(StatusCode::TableNotFound,
                             std::format("таблица \"{}\" не найдена", name));
    }
    tables_.erase(tables_.begin() + static_cast<std::ptrdiff_t>(*index));
    return Status::success();
}

/// Найти таблицу.
Result<const TableInfo*> Catalog::find_table(std::string_view name) const {
    const auto index = find_index(name);
    if (!index.has_value()) {
        return Status::error(StatusCode::TableNotFound,
                             std::format("таблица \"{}\" не найдена", name));
    }
    return &tables_[*index];
}

/// Есть ли таблица с таким именем.
bool Catalog::table_exists(std::string_view name) const {
    return find_index(name).has_value();
}

/// Имена таблиц, отсортированные без учёта регистра.
std::vector<std::string> Catalog::table_names() const {
    std::vector<std::string> names;
    names.reserve(tables_.size());
    for (const TableInfo& table : tables_) {
        names.push_back(table.name);
    }

    std::sort(names.begin(), names.end(), [](const std::string& lhs, const std::string& rhs) {
        const std::string left = to_lower_ascii(lhs);
        const std::string right = to_lower_ascii(rhs);
        if (left != right) {
            return left < right;
        }
        return lhs < rhs;
    });
    return names;
}

/// Индекс таблицы по имени без учёта регистра.
std::optional<std::size_t> Catalog::find_index(std::string_view name) const {
    for (std::size_t i = 0; i < tables_.size(); ++i) {
        if (iequals(tables_[i].name, name)) {
            return i;
        }
    }
    return std::nullopt;
}

/// Запомнить первую страницу таблицы.
Status Catalog::set_first_page_id(std::string_view name, std::uint32_t page_id) {
    const auto index = find_index(name);
    if (!index.has_value()) {
        return Status::error(StatusCode::TableNotFound,
                             std::format("таблица \"{}\" не найдена", name));
    }
    tables_[*index].first_page_id = page_id;
    return Status::success();
}

/// Добавить индекс таблицы.
Status Catalog::create_index(std::string_view table, IndexInfo index) {
    const auto table_index = find_index(table);
    if (!table_index.has_value()) {
        return Status::error(StatusCode::TableNotFound,
                             std::format("таблица \"{}\" не найдена", table));
    }
    if (index.name.empty() || index.column.empty()) {
        return Status::error(StatusCode::InvalidArgument,
                             "имя индекса и колонка не могут быть пустыми");
    }
    if (index.root_page_id == kInvalidPageId) {
        return Status::error(StatusCode::InvalidArgument,
                             "у индекса нет корневой страницы");
    }
    if (index_name_exists(index.name)) {
        return Status::error(StatusCode::IndexAlreadyExists,
                             std::format("индекс \"{}\" уже существует", index.name));
    }
    if (tables_[*table_index].schema.index_of(index.column).has_value() == false) {
        return Status::error(StatusCode::ColumnNotFound,
                             std::format("колонка \"{}\" не найдена", index.column));
    }

    tables_[*table_index].indexes.push_back(std::move(index));
    return Status::success();
}

/// Удалить индекс таблицы.
Status Catalog::drop_index(std::string_view table, std::string_view index_name) {
    const auto table_index = find_index(table);
    if (!table_index.has_value()) {
        return Status::error(StatusCode::TableNotFound,
                             std::format("таблица \"{}\" не найдена", table));
    }
    std::vector<IndexInfo>& indexes = tables_[*table_index].indexes;
    const auto found = std::find_if(indexes.begin(), indexes.end(),
                                    [&](const IndexInfo& index) {
                                        return iequals(index.name, index_name);
                                    });
    if (found == indexes.end()) {
        return Status::error(StatusCode::IndexNotFound,
                             std::format("индекс \"{}\" не найден", index_name));
    }
    indexes.erase(found);
    return Status::success();
}

/// Обновить корень индекса.
Status Catalog::set_index_root(std::string_view table, std::string_view index_name,
                               std::uint32_t root_page_id) {
    const auto table_index = find_index(table);
    if (!table_index.has_value()) {
        return Status::error(StatusCode::TableNotFound,
                             std::format("таблица \"{}\" не найдена", table));
    }
    for (IndexInfo& index : tables_[*table_index].indexes) {
        if (iequals(index.name, index_name)) {
            index.root_page_id = root_page_id;
            return Status::success();
        }
    }
    return Status::error(StatusCode::IndexNotFound,
                         std::format("индекс \"{}\" не найден", index_name));
}

/// Найти индекс по колонке таблицы.
const IndexInfo* Catalog::find_index(std::string_view table,
                                     std::string_view column) const {
    const auto table_index = find_index(table);
    if (!table_index.has_value()) {
        return nullptr;
    }
    for (const IndexInfo& index : tables_[*table_index].indexes) {
        if (iequals(index.column, column)) {
            return &index;
        }
    }
    return nullptr;
}

/// Найти индекс по имени во всём каталоге.
Result<std::pair<std::string, const IndexInfo*>> Catalog::find_index_by_name(
    std::string_view index_name) const {
    for (const TableInfo& table : tables_) {
        for (const IndexInfo& index : table.indexes) {
            if (iequals(index.name, index_name)) {
                return std::make_pair(table.name, &index);
            }
        }
    }
    return Status::error(StatusCode::IndexNotFound,
                         std::format("индекс \"{}\" не найден", index_name));
}

/// Есть ли индекс с таким именем.
bool Catalog::index_name_exists(std::string_view index_name) const {
    for (const TableInfo& table : tables_) {
        for (const IndexInfo& index : table.indexes) {
            if (iequals(index.name, index_name)) {
                return true;
            }
        }
    }
    return false;
}

/// Сериализовать каталог.
std::vector<std::uint8_t> Catalog::serialize() const {
    ByteWriter writer;
    writer.u32(kCatalogMagic);
    writer.u32(kCatalogVersion);
    writer.u32(static_cast<std::uint32_t>(tables_.size()));

    for (const TableInfo& table : tables_) {
        writer.string16(table.name);
        writer.u32(table.first_page_id);
        writer.u16(static_cast<std::uint16_t>(table.schema.size()));

        for (const Column& column : table.schema.columns()) {
            writer.string16(column.name);
            writer.u8(static_cast<std::uint8_t>(column.type));
            writer.u32(static_cast<std::uint32_t>(column.varchar_length));

            std::uint8_t flags = 0;
            if (column.not_null) {
                flags |= kFlagNotNull;
            }
            if (column.primary_key) {
                flags |= kFlagPrimary;
            }
            if (column.unique) {
                flags |= kFlagUnique;
            }
            if (column.has_default) {
                flags |= kFlagDefault;
            }
            writer.u8(flags);

            if (column.has_default) {
                write_value(writer, column.default_value);
            }
        }

        writer.u32(static_cast<std::uint32_t>(table.indexes.size()));
        for (const IndexInfo& index : table.indexes) {
            writer.string16(index.name);
            writer.string16(index.column);
            writer.u32(index.root_page_id);
            writer.u8(index.unique ? 1 : 0);
        }
    }

    return writer.take();
}

/// Загрузить каталог из байтов.
Status Catalog::deserialize(std::span<const std::uint8_t> data) {
    ByteReader reader(data);

    std::uint32_t magic = 0;
    std::uint32_t version = 0;
    std::uint32_t table_count = 0;
    if (!reader.u32(magic) || !reader.u32(version) || !reader.u32(table_count)) {
        return corrupted("заголовок каталога обрывается");
    }
    if (magic != kCatalogMagic) {
        return corrupted("неверная магия каталога");
    }
    if (version != 1 && version != kCatalogVersion) {
        return corrupted(std::format("неподдерживаемая версия каталога {}", version));
    }
    const bool has_indexes = version >= 2;
    if (table_count > 1'000'000u) {
        return corrupted(std::format("подозрительное число таблиц: {}", table_count));
    }

    std::vector<TableInfo> tables;
    tables.reserve(table_count);

    for (std::uint32_t table_index = 0; table_index < table_count; ++table_index) {
        std::string table_name;
        std::uint32_t first_page_id = kInvalidPageId;
        std::uint16_t column_count = 0;
        if (!reader.string16(table_name) || !reader.u32(first_page_id) ||
            !reader.u16(column_count)) {
            return corrupted("каталог обрывается на описании таблицы");
        }
        if (table_name.empty()) {
            return corrupted("в каталоге пустое имя таблицы");
        }

        std::vector<Column> columns;
        columns.reserve(column_count);
        for (std::uint16_t column_index = 0; column_index < column_count; ++column_index) {
            std::string column_name;
            std::uint8_t type_byte = 0;
            std::uint32_t varchar_length = 0;
            std::uint8_t flags = 0;
            if (!reader.string16(column_name) || !reader.u8(type_byte) ||
                !reader.u32(varchar_length) || !reader.u8(flags)) {
                return corrupted("каталог обрывается на описании колонки");
            }
            if (type_byte > static_cast<std::uint8_t>(TypeId::Varchar)) {
                return corrupted(std::format("неизвестный тип колонки: {}", type_byte));
            }

            Column column;
            column.name = std::move(column_name);
            column.type = static_cast<TypeId>(type_byte);
            column.varchar_length = varchar_length;
            column.not_null = (flags & kFlagNotNull) != 0;
            column.primary_key = (flags & kFlagPrimary) != 0;
            column.unique = (flags & kFlagUnique) != 0;
            column.has_default = (flags & kFlagDefault) != 0;
            if (column.has_default) {
                const Status read = read_value(reader, column.default_value);
                if (!read.ok()) {
                    return read;
                }
            }
            columns.push_back(std::move(column));
        }

        std::vector<IndexInfo> indexes;
        if (has_indexes) {
            std::uint32_t index_count = 0;
            if (!reader.u32(index_count)) {
                return corrupted("каталог обрывается на числе индексов");
            }
            if (index_count > 10'000u) {
                return corrupted(std::format("подозрительное число индексов: {}", index_count));
            }
            indexes.reserve(index_count);
            for (std::uint32_t index_number = 0; index_number < index_count; ++index_number) {
                IndexInfo index;
                std::uint8_t unique_flag = 0;
                if (!reader.string16(index.name) || !reader.string16(index.column) ||
                    !reader.u32(index.root_page_id) || !reader.u8(unique_flag)) {
                    return corrupted("каталог обрывается на описании индекса");
                }
                index.unique = unique_flag != 0;
                if (index.name.empty() || index.column.empty() ||
                    index.root_page_id == kInvalidPageId) {
                    return corrupted("некорректное описание индекса в каталоге");
                }
                indexes.push_back(std::move(index));
            }
        }

        Schema schema(std::move(columns));
        const Status valid = schema.validate();
        if (!valid.ok()) {
            return corrupted(std::format("схема таблицы \"{}\" некорректна: {}", table_name,
                                         valid.message()));
        }
        tables.push_back(TableInfo{std::move(table_name), std::move(schema), first_page_id,
                                   std::move(indexes)});
    }

    tables_ = std::move(tables);
    return Status::success();
}

}  // namespace minidb
