// MiniDB — реализация базы данных
//
//  Открытие файла, загрузка каталога из системных страниц, выполнение DDL,
//  INSERT и SELECT через TableHeap. Каталог сохраняется после DDL и при
//  закрытии; INSERT сначала проверяет и кодирует все строки, затем пишет их.

#include "minidb/exec/database.hpp"

#include "minidb/common/byte_io.hpp"
#include "minidb/common/logging.hpp"
#include "minidb/common/string_utils.hpp"
#include "minidb/exec/constant_evaluator.hpp"
#include "minidb/storage/tuple_codec.hpp"

#include <algorithm>
#include <cstring>
#include <format>
#include <span>
#include <utility>
#include <vector>

namespace minidb {
namespace {

/// Размер буферного пула по умолчанию.
constexpr std::size_t kDefaultBufferPoolBytes = 64ull * 1024ull * 1024ull;

/// Защита от зацикливания цепочки страниц каталога.
constexpr std::uint64_t kMaxCatalogPages = 1'000'000;

/// Полезная нагрузка одной страницы каталога.
constexpr std::size_t kCatalogChunkOffset = kPageHeaderSize + 4;
constexpr std::size_t kCatalogPayload = kPageSize - kCatalogChunkOffset;

/// Ключ таблицы для внутренних map (имена без учёта регистра).
std::string table_key(std::string_view name) {
    return to_lower_ascii(trim_copy(name));
}

/// Спецификация COUNT в SELECT.
struct CountSpec {
    bool star = false;
    std::size_t column = 0;
    std::string header;
};

/// Выходная колонка обычного SELECT.
struct OutputColumn {
    std::size_t column = 0;
    std::string header;
};

}  // namespace

/// Создать объект вокруг открытого файла.
Database::Database(std::unique_ptr<DiskManager> disk, std::size_t buffer_pool_bytes)
    : disk_(std::move(disk)) {
    if (buffer_pool_bytes == 0) {
        buffer_pool_bytes = kDefaultBufferPoolBytes;
    }
    std::size_t frames = buffer_pool_bytes / kPageSize;
    if (frames == 0) {
        frames = 1;
    }
    buffer_pool_ = std::make_unique<BufferPoolManager>(*disk_, frames);
}

/// Открыть существующую БД или создать новую.
Result<std::unique_ptr<Database>> Database::open(const std::string& path, bool create_new,
                                                 std::size_t buffer_pool_bytes) {
    if (path.empty()) {
        return Status::error(StatusCode::InvalidArgument, "не указан путь к файлу БД");
    }

    auto disk = DiskManager::open(path, create_new);
    if (!disk.ok()) {
        return disk.status();
    }

    std::unique_ptr<Database> database(
        new Database(std::move(disk).value(), buffer_pool_bytes));
    const Status initialized = database->initialize_catalog();
    if (!initialized.ok()) {
        return initialized;
    }
    return database;
}

/// Закрыть БД: сохранить каталог и сбросить страницы.
Database::~Database() {
    if (catalog_dirty_) {
        const Status saved = save_catalog();
        if (!saved.ok()) {
            log::error("не удалось сохранить каталог: {}", saved.message());
        }
    }
    if (buffer_pool_) {
        const Status flushed = buffer_pool_->flush_all();
        if (!flushed.ok()) {
            log::error("не удалось сбросить страницы: {}", flushed.message());
        }
    }
    if (disk_) {
        const Status flushed = disk_->flush();
        if (!flushed.ok()) {
            log::error("не удалось сбросить файл БД: {}", flushed.message());
        }
    }
}

/// Загрузить каталог и привязать heap'ы.
Status Database::initialize_catalog() {
    if (disk_->catalog_root_page_id() == kInvalidPageId) {
        return save_catalog();
    }

    const Status loaded = load_catalog();
    if (!loaded.ok()) {
        return loaded;
    }

    for (const TableInfo& table : catalog_.tables()) {
        auto heap = std::make_unique<TableHeap>(*buffer_pool_, table.first_page_id);
        if (!heap->init_status().ok()) {
            return heap->init_status();
        }
        heaps_[table_key(table.name)] = std::move(heap);
    }
    return Status::success();
}

/// Прочитать каталог из цепочки страниц.
Status Database::load_catalog() {
    const std::uint32_t root = disk_->catalog_root_page_id();
    if (root == kInvalidPageId) {
        return Status::success();
    }

    std::vector<std::uint8_t> blob;
    std::uint32_t current = root;
    std::uint64_t visited = 0;
    while (current != kInvalidPageId) {
        if (++visited > kMaxCatalogPages) {
            return Status::error(StatusCode::FileCorrupted,
                                 "цепочка страниц каталога зациклена");
        }

        auto page = buffer_pool_->fetch_page(current);
        if (!page.ok()) {
            return page.status();
        }
        if (page.value()->type() != PageType::Catalog) {
            (void)buffer_pool_->unpin_page(current, false);
            return Status::error(StatusCode::FileCorrupted,
                                 std::format("страница {} не является страницей каталога",
                                             current));
        }

        const std::uint32_t chunk_size = load_u32(page.value()->data() + kPageHeaderSize);
        if (chunk_size > kCatalogPayload) {
            (void)buffer_pool_->unpin_page(current, false);
            return Status::error(StatusCode::FileCorrupted,
                                 std::format("страница каталога {} имеет неверный размер {}",
                                             current, chunk_size));
        }
        blob.insert(blob.end(), page.value()->data() + kCatalogChunkOffset,
                    page.value()->data() + kCatalogChunkOffset + chunk_size);

        const std::uint32_t next = page.value()->next_page_id();
        (void)buffer_pool_->unpin_page(current, false);
        current = next;
    }

    return catalog_.deserialize(blob);
}

/// Сохранить каталог в цепочку системных страниц.
Status Database::save_catalog() {
    const std::vector<std::uint8_t> blob = catalog_.serialize();
    const std::size_t required =
        std::max<std::size_t>(1, (blob.size() + kCatalogPayload - 1) / kCatalogPayload);

    std::vector<std::uint32_t> pages;
    std::uint32_t current = disk_->catalog_root_page_id();
    std::uint64_t visited = 0;
    while (current != kInvalidPageId) {
        if (++visited > kMaxCatalogPages) {
            return Status::error(StatusCode::FileCorrupted,
                                 "цепочка страниц каталога зациклена");
        }
        pages.push_back(current);
        auto page = buffer_pool_->fetch_page(current);
        if (!page.ok()) {
            return page.status();
        }
        const std::uint32_t next = page.value()->next_page_id();
        (void)buffer_pool_->unpin_page(current, false);
        current = next;
    }

    while (pages.size() < required) {
        std::uint32_t page_id = kInvalidPageId;
        auto page = buffer_pool_->new_page(page_id);
        if (!page.ok()) {
            return page.status();
        }
        page.value()->zero();
        page.value()->set_page_id(page_id);
        page.value()->set_type(PageType::Catalog);
        page.value()->set_next_page_id(kInvalidPageId);
        const Status unpinned = buffer_pool_->unpin_page(page_id, true);
        if (!unpinned.ok()) {
            return unpinned;
        }
        pages.push_back(page_id);
    }

    for (std::size_t i = 0; i < required; ++i) {
        auto page = buffer_pool_->fetch_page(pages[i]);
        if (!page.ok()) {
            return page.status();
        }

        page.value()->zero();
        page.value()->set_page_id(pages[i]);
        page.value()->set_type(PageType::Catalog);
        page.value()->set_next_page_id(i + 1 < required ? pages[i + 1] : kInvalidPageId);

        const std::size_t offset = i * kCatalogPayload;
        const std::size_t chunk = std::min(kCatalogPayload, blob.size() - offset);
        store_u32(page.value()->data() + kPageHeaderSize, static_cast<std::uint32_t>(chunk));
        std::memcpy(page.value()->data() + kCatalogChunkOffset, blob.data() + offset, chunk);

        const Status unpinned = buffer_pool_->unpin_page(pages[i], true);
        if (!unpinned.ok()) {
            return unpinned;
        }
    }

    const Status root_set = disk_->set_catalog_root_page_id(pages.front());
    if (!root_set.ok()) {
        return root_set;
    }

    catalog_dirty_ = false;
    const Status flushed = buffer_pool_->flush_all();
    if (!flushed.ok()) {
        return flushed;
    }
    return disk_->flush();
}

/// Сбросить всё на диск.
Status Database::flush() {
    if (catalog_dirty_) {
        const Status saved = save_catalog();
        if (!saved.ok()) {
            return saved;
        }
    }
    const Status flushed = buffer_pool_->flush_all();
    if (!flushed.ok()) {
        return flushed;
    }
    return disk_->flush();
}

/// Найти heap таблицы.
Result<TableHeap*> Database::table_heap(std::string_view name) {
    const auto found = heaps_.find(table_key(name));
    if (found == heaps_.end()) {
        return Status::error(StatusCode::TableNotFound,
                             std::format("таблица \"{}\" не найдена", name));
    }
    return found->second.get();
}

/// Найти heap таблицы только для чтения.
const TableHeap* Database::find_heap(std::string_view name) const {
    const auto found = heaps_.find(table_key(name));
    return found == heaps_.end() ? nullptr : found->second.get();
}

/// Выполнить DDL.
Result<exec::DdlResult> Database::execute_ddl(const sql::Statement& statement) {
    auto result = exec::execute_ddl(catalog_, statement);
    if (!result.ok()) {
        return result.status();
    }

    switch (statement.kind()) {
        case sql::StatementKind::CreateTable: {
            const auto& create = static_cast<const sql::CreateTableStmt&>(statement);
            auto table = catalog_.find_table(create.table);
            if (!table.ok()) {
                return table.status();
            }
            auto heap = std::make_unique<TableHeap>(*buffer_pool_, table.value()->first_page_id);
            if (!heap->init_status().ok()) {
                return heap->init_status();
            }
            heaps_[table_key(table.value()->name)] = std::move(heap);
            catalog_dirty_ = true;
            break;
        }
        case sql::StatementKind::DropTable: {
            const auto& drop = static_cast<const sql::DropTableStmt&>(statement);
            heaps_.erase(table_key(drop.table));
            catalog_dirty_ = true;
            break;
        }
        case sql::StatementKind::DescribeTable:
        case sql::StatementKind::Insert:
        case sql::StatementKind::Select:
            break;
    }

    if (catalog_dirty_) {
        const Status saved = save_catalog();
        if (!saved.ok()) {
            return saved;
        }
    }
    return result;
}

/// Проверить и закодировать одну строку INSERT.
Result<std::vector<std::uint8_t>> Database::prepare_row(
    const Schema& schema, const std::vector<std::size_t>& targets,
    const std::vector<sql::ExprPtr>& expressions) const {
    if (expressions.size() != targets.size()) {
        return Status::error(StatusCode::InvalidArgument,
                             std::format("в строке {} значений, ожидалось {}", expressions.size(),
                                         targets.size()));
    }

    std::vector<Value> values(schema.size(), Value::null());
    std::vector<bool> provided(schema.size(), false);

    for (std::size_t i = 0; i < targets.size(); ++i) {
        auto evaluated = exec::evaluate_constant(*expressions[i]);
        if (!evaluated.ok()) {
            return evaluated.status();
        }
        values[targets[i]] = std::move(evaluated).value();
        provided[targets[i]] = true;
    }

    for (std::size_t i = 0; i < schema.size(); ++i) {
        const Column& column = schema.at(i);
        if (!provided[i] && column.has_default) {
            values[i] = column.default_value;
        }

        if (values[i].is_null()) {
            if (!column.accepts_null()) {
                return Status::error(
                    StatusCode::NullConstraintViolation,
                    std::format("колонка \"{}\" не может быть NULL", column.name));
            }
            continue;
        }

        auto cast = values[i].cast_to(column.type);
        if (!cast.ok()) {
            return Status::error(
                StatusCode::TypeMismatch,
                std::format("колонка \"{}\": {}", column.name, cast.status().message()));
        }
        if (column.type == TypeId::Varchar &&
            utf8_length(cast.value().as_varchar()) > column.varchar_length) {
            return Status::error(
                StatusCode::ConstraintViolation,
                std::format("значение колонки \"{}\" длиннее VARCHAR({})", column.name,
                            column.varchar_length));
        }
        values[i] = std::move(cast).value();
    }

    return TupleCodec::encode(schema, values);
}

/// Выполнить INSERT.
Result<exec::InsertResult> Database::execute_insert(const sql::InsertStmt& statement) {
    auto table = catalog_.find_table(statement.table);
    if (!table.ok()) {
        return table.status();
    }
    auto heap = table_heap(statement.table);
    if (!heap.ok()) {
        return heap.status();
    }

    const Schema& schema = table.value()->schema;
    std::vector<std::size_t> targets;
    if (statement.columns.empty()) {
        targets.reserve(schema.size());
        for (std::size_t i = 0; i < schema.size(); ++i) {
            targets.push_back(i);
        }
    } else {
        targets.reserve(statement.columns.size());
        for (const std::string& name : statement.columns) {
            const auto index = schema.index_of(name);
            if (!index.has_value()) {
                return Status::error(StatusCode::ColumnNotFound,
                                     std::format("колонка \"{}\" не найдена в таблице \"{}\"",
                                                 name, table.value()->name));
            }
            if (std::find(targets.begin(), targets.end(), *index) != targets.end()) {
                return Status::error(StatusCode::InvalidArgument,
                                     std::format("колонка \"{}\" указана дважды", name));
            }
            targets.push_back(*index);
        }
    }

    if (statement.rows.empty()) {
        return Status::error(StatusCode::InvalidArgument, "INSERT без значений");
    }

    std::vector<std::vector<std::uint8_t>> encoded;
    encoded.reserve(statement.rows.size());
    for (const std::vector<sql::ExprPtr>& row : statement.rows) {
        auto prepared = prepare_row(schema, targets, row);
        if (!prepared.ok()) {
            return prepared.status();
        }
        encoded.push_back(std::move(prepared).value());
    }

    std::size_t inserted = 0;
    for (const std::vector<std::uint8_t>& bytes : encoded) {
        auto rid = heap.value()->insert_tuple(bytes);
        if (!rid.ok()) {
            return rid.status();
        }
        ++inserted;
    }

    const std::string name = table.value()->name;
    if (table.value()->first_page_id != heap.value()->first_page_id()) {
        const Status updated =
            catalog_.set_first_page_id(name, heap.value()->first_page_id());
        if (!updated.ok()) {
            return updated;
        }
        catalog_dirty_ = true;
    }

    return exec::InsertResult{inserted, std::format("INSERT {}  ·  строк вставлено {}", name,
                                                    inserted)};
}

/// Выполнить SELECT.
Result<exec::SelectResult> Database::execute_select(const sql::SelectStmt& statement) {
    if (statement.distinct) {
        return Status::error(StatusCode::NotImplemented,
                             "DISTINCT появится на этапе 4");
    }

    if (!statement.has_from) {
        exec::SelectResult result;
        std::vector<Value> row;
        for (const sql::SelectItem& item : statement.items) {
            if (item.star || item.expr == nullptr) {
                return Status::error(StatusCode::InvalidArgument,
                                     "SELECT * требует FROM");
            }
            auto value = exec::evaluate_constant(*item.expr);
            if (!value.ok()) {
                return value.status();
            }
            row.push_back(std::move(value).value());
            result.headers.push_back(item.alias.empty() ? std::string{"expr"} : item.alias);
        }
        result.rows.push_back(std::move(row));
        result.summary = "SELECT  ·  1 строка  ·  без FROM";
        return result;
    }

    if (statement.where != nullptr) {
        return Status::error(StatusCode::NotImplemented,
                             "WHERE появится на этапе 4");
    }

    auto table = catalog_.find_table(statement.from_table);
    if (!table.ok()) {
        return table.status();
    }
    auto heap = table_heap(statement.from_table);
    if (!heap.ok()) {
        return heap.status();
    }

    const Schema& schema = table.value()->schema;
    const bool has_function = std::any_of(
        statement.items.begin(), statement.items.end(), [](const sql::SelectItem& item) {
            return item.expr != nullptr && item.expr->kind() == sql::ExprKind::FunctionCall;
        });

    if (has_function) {
        std::vector<CountSpec> counts;
        for (const sql::SelectItem& item : statement.items) {
            if (item.expr == nullptr || item.expr->kind() != sql::ExprKind::FunctionCall) {
                return Status::error(StatusCode::NotImplemented,
                                     "смешивать COUNT и обычные колонки пока нельзя");
            }
            const auto& call = static_cast<const sql::FunctionCallExpr&>(*item.expr);
            if (!iequals(call.name, "COUNT")) {
                return Status::error(StatusCode::NotImplemented,
                                     std::format("функция {} появится на этапе 6", call.name));
            }

            CountSpec spec;
            spec.star = call.star;
            if (call.star) {
                spec.header = item.alias.empty() ? "COUNT(*)" : item.alias;
            } else {
                if (call.args.size() != 1 || call.args[0]->kind() != sql::ExprKind::ColumnRef) {
                    return Status::error(StatusCode::NotImplemented,
                                         "COUNT поддерживает * или имя колонки");
                }
                const auto& ref = static_cast<const sql::ColumnRefExpr&>(*call.args[0]);
                const auto index = schema.index_of(ref.name);
                if (!index.has_value()) {
                    return Status::error(
                        StatusCode::ColumnNotFound,
                        std::format("колонка \"{}\" не найдена в таблице \"{}\"", ref.name,
                                    table.value()->name));
                }
                spec.column = *index;
                spec.header = item.alias.empty() ? std::format("COUNT({})", schema.at(*index).name)
                                                 : item.alias;
            }
            counts.push_back(std::move(spec));
        }

        auto scan = heap.value()->scan();
        if (!scan.ok()) {
            return scan.status();
        }

        const bool needs_decode = std::any_of(counts.begin(), counts.end(),
                                              [](const CountSpec& spec) { return !spec.star; });
        std::vector<std::uint64_t> totals(counts.size(), 0);

        if (!needs_decode) {
            for (std::uint64_t& total : totals) {
                total = scan.value().tuples.size();
            }
        } else {
            for (const StoredTuple& stored : scan.value().tuples) {
                auto values = TupleCodec::decode(schema, stored.data);
                if (!values.ok()) {
                    return values.status();
                }
                for (std::size_t i = 0; i < counts.size(); ++i) {
                    if (counts[i].star || !values.value()[counts[i].column].is_null()) {
                        ++totals[i];
                    }
                }
            }
        }

        exec::SelectResult result;
        std::vector<Value> row;
        for (std::size_t i = 0; i < counts.size(); ++i) {
            result.headers.push_back(counts[i].header);
            row.push_back(Value::make_bigint(static_cast<std::int64_t>(totals[i])));
        }
        result.rows.push_back(std::move(row));
        result.summary = std::format("SELECT  ·  1 строка  ·  SeqScan  ·  страниц: {}",
                                     scan.value().pages_read);
        return result;
    }

    std::vector<OutputColumn> columns;
    if (statement.items.size() == 1 && statement.items.front().star) {
        columns.reserve(schema.size());
        for (std::size_t i = 0; i < schema.size(); ++i) {
            columns.push_back(OutputColumn{i, schema.at(i).name});
        }
    } else {
        for (const sql::SelectItem& item : statement.items) {
            if (item.star) {
                return Status::error(StatusCode::NotImplemented,
                                     "SELECT * нельзя смешивать с другими выражениями");
            }
            if (item.expr == nullptr || item.expr->kind() != sql::ExprKind::ColumnRef) {
                return Status::error(StatusCode::NotImplemented,
                                     "выражения в SELECT появятся на этапе 4");
            }
            const auto& ref = static_cast<const sql::ColumnRefExpr&>(*item.expr);
            if (!ref.table.empty() && !iequals(ref.table, statement.from_table) &&
                !iequals(ref.table, statement.from_alias)) {
                return Status::error(
                    StatusCode::ColumnNotFound,
                    std::format("таблица \"{}\" не совпадает с FROM {}", ref.table,
                                statement.from_table));
            }
            const auto index = schema.index_of(ref.name);
            if (!index.has_value()) {
                return Status::error(
                    StatusCode::ColumnNotFound,
                    std::format("колонка \"{}\" не найдена в таблице \"{}\"", ref.name,
                                table.value()->name));
            }
            columns.push_back(OutputColumn{*index, item.alias.empty() ? schema.at(*index).name
                                                                      : item.alias});
        }
    }

    auto scan = heap.value()->scan();
    if (!scan.ok()) {
        return scan.status();
    }

    exec::SelectResult result;
    result.headers.reserve(columns.size());
    for (const OutputColumn& column : columns) {
        result.headers.push_back(column.header);
    }
    result.rows.reserve(scan.value().tuples.size());

    for (const StoredTuple& stored : scan.value().tuples) {
        auto values = TupleCodec::decode(schema, stored.data);
        if (!values.ok()) {
            return values.status();
        }
        std::vector<Value> row;
        row.reserve(columns.size());
        for (const OutputColumn& column : columns) {
            row.push_back(values.value()[column.column]);
        }
        result.rows.push_back(std::move(row));
    }

    result.summary = std::format("SELECT  ·  строк: {}  ·  SeqScan  ·  страниц: {}",
                                 result.rows.size(), scan.value().pages_read);
    return result;
}

/// Число живых строк таблицы.
Result<std::uint64_t> Database::row_count(std::string_view table) const {
    const TableHeap* heap = find_heap(table);
    if (heap == nullptr) {
        return Status::error(StatusCode::TableNotFound,
                             std::format("таблица \"{}\" не найдена", table));
    }
    return heap->count_rows();
}

}  // namespace minidb
