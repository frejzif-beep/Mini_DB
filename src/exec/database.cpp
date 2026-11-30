// MiniDB — реализация базы данных
//
//  Открытие файла, каталог на диске, DDL, INSERT, SELECT с WHERE/ORDER BY/
//  LIMIT/DISTINCT, UPDATE и DELETE. SELECT выполняется конвейером:
//  SeqScan -> Filter -> Project -> Distinct -> Sort -> Limit/Offset.
//  Каталог сохраняется после DDL и при закрытии; страницы DROP TABLE
//  возвращаются в free list.

#include "minidb/exec/database.hpp"

#include "minidb/common/byte_io.hpp"
#include "minidb/common/logging.hpp"
#include "minidb/common/string_utils.hpp"
#include "minidb/exec/binder.hpp"
#include "minidb/exec/constant_evaluator.hpp"
#include "minidb/exec/expression_evaluator.hpp"
#include "minidb/index/bplus_tree.hpp"
#include "minidb/storage/slotted_page.hpp"
#include "minidb/storage/tuple_codec.hpp"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <format>
#include <optional>
#include <span>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace minidb {
namespace {

using exec::Binder;
using exec::Row;
using exec::RowContext;
using exec::evaluate_expression;
using exec::evaluate_truth;
using exec::format_expression;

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

/// Выходная колонка SELECT.
struct OutputColumn {
    const sql::Expr* expression = nullptr;
    std::optional<std::size_t> column;
    std::string header;
};

/// Ключ сортировки.
struct SortKey {
    const sql::Expr* expression = nullptr;
    bool descending = false;
};

/// Строка после проекции вместе с ключами сортировки.
struct ProjectedRow {
    Row values;
    std::vector<Value> sort_keys;
};

/// Найденный индекс и границы для IndexScan.
struct IndexPredicate {
    const IndexInfo* index = nullptr;
    std::size_t column = 0;
    bool has_low = false;
    Value low;
    bool has_high = false;
    Value high;
};

/// Найти индекс таблицы по колонке.
const IndexInfo* table_index_for(const TableInfo& table, std::string_view column) {
    for (const IndexInfo& index : table.indexes) {
        if (iequals(index.column, column)) {
            return &index;
        }
    }
    return nullptr;
}

/// Подобрать индексный предикат вида `колонка <оп> литерал`.
std::optional<IndexPredicate> make_index_predicate(const TableInfo& table,
                                                   const sql::Expr* where) {
    if (where == nullptr || where->kind() != sql::ExprKind::Binary) {
        return std::nullopt;
    }
    const auto& binary = static_cast<const sql::BinaryExpr&>(*where);
    if (binary.op == sql::BinaryExpr::Op::And) {
        if (auto left = make_index_predicate(table, binary.left.get())) {
            return left;
        }
        return make_index_predicate(table, binary.right.get());
    }

    const sql::Expr* column_side = binary.left.get();
    const sql::Expr* literal_side = binary.right.get();
    bool swapped = false;
    if (column_side->kind() != sql::ExprKind::ColumnRef ||
        literal_side->kind() != sql::ExprKind::Literal) {
        column_side = binary.right.get();
        literal_side = binary.left.get();
        swapped = true;
    }
    if (column_side->kind() != sql::ExprKind::ColumnRef ||
        literal_side->kind() != sql::ExprKind::Literal) {
        return std::nullopt;
    }

    const auto& reference = static_cast<const sql::ColumnRefExpr&>(*column_side);
    if (!reference.table.empty() && !iequals(reference.table, table.name)) {
        return std::nullopt;
    }
    const auto column = table.schema.index_of(reference.name);
    if (!column.has_value()) {
        return std::nullopt;
    }
    const IndexInfo* index = table_index_for(table, table.schema.at(*column).name);
    if (index == nullptr) {
        return std::nullopt;
    }

    const Value literal = static_cast<const sql::LiteralExpr&>(*literal_side).value;
    if (literal.is_null()) {
        return std::nullopt;
    }

    sql::BinaryExpr::Op op = binary.op;
    if (swapped) {
        switch (op) {
            case sql::BinaryExpr::Op::Lt: op = sql::BinaryExpr::Op::Gt; break;
            case sql::BinaryExpr::Op::LtEq: op = sql::BinaryExpr::Op::GtEq; break;
            case sql::BinaryExpr::Op::Gt: op = sql::BinaryExpr::Op::Lt; break;
            case sql::BinaryExpr::Op::GtEq: op = sql::BinaryExpr::Op::LtEq; break;
            default: break;
        }
    }

    IndexPredicate predicate;
    predicate.index = index;
    predicate.column = *column;
    switch (op) {
        case sql::BinaryExpr::Op::Eq:
            predicate.has_low = true;
            predicate.low = literal;
            predicate.has_high = true;
            predicate.high = literal;
            return predicate;
        case sql::BinaryExpr::Op::Gt:
        case sql::BinaryExpr::Op::GtEq:
            predicate.has_low = true;
            predicate.low = literal;
            return predicate;
        case sql::BinaryExpr::Op::Lt:
        case sql::BinaryExpr::Op::LtEq:
            predicate.has_high = true;
            predicate.high = literal;
            return predicate;
        default:
            return std::nullopt;
    }
}

/// Прочитать строку из закодированного кортежа.
Result<Row> decode_row(const Schema& schema, std::span<const std::uint8_t> data) {
    return TupleCodec::decode(schema, data);
}

/// Проверить, проходит ли строка WHERE (NULL считается ложью).
Result<bool> matches_where(const sql::Expr* where, const Row& row, const RowContext& context) {
    if (where == nullptr) {
        return true;
    }
    auto truth = evaluate_truth(*where, row, context);
    if (!truth.ok()) {
        return truth.status();
    }
    return truth.value().has_value() && *truth.value();
}

/// Уникальный строковый ключ одного значения.
std::string value_key(const Value& value) {
    std::string key;
    key += static_cast<char>('0' + static_cast<int>(value.type()));
    key += ':';
    const std::string text = value.to_string();
    key += std::to_string(text.size());
    key += ':';
    key += text;
    return key;
}

/// Уникальный ключ строки для DISTINCT.
std::string row_key(const Row& row) {
    std::string key;
    for (const Value& value : row) {
        const std::string text = value.to_string();
        key += static_cast<char>('0' + static_cast<int>(value.type()));
        key += ':';
        key += std::to_string(text.size());
        key += ':';
        key += text;
        key += ';';
    }
    return key;
}

/// Сравнить значения для ORDER BY.
int compare_sort_values(const Value& left, const Value& right) {
    const auto ordering = left.total_order(right);
    if (ordering < 0) {
        return -1;
    }
    if (ordering > 0) {
        return 1;
    }
    return 0;
}

/// Заголовок элемента SELECT.
std::string select_header(const sql::SelectItem& item) {
    if (!item.alias.empty()) {
        return item.alias;
    }
    if (item.star) {
        return "*";
    }
    return item.expr != nullptr ? format_expression(*item.expr) : "?";
}

/// Строка плана с отступом.
std::string plan_line(std::size_t level, std::string_view text) {
    std::string result;
    if (level > 0) {
        result.append((level - 1) * 3, ' ');
        result += "└─ ";
    }
    result += text;
    result += '\n';
    return result;
}

/// Описание ORDER BY для EXPLAIN.
std::string order_by_text(const std::vector<sql::OrderByItem>& items) {
    std::string text = "Sort (";
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (i > 0) {
            text += ", ";
        }
        text += format_expression(*items[i].expr);
        text += items[i].descending ? " DESC" : " ASC";
    }
    text += ')';
    return text;
}

/// Применить OFFSET/LIMIT к вектору строк.
template <typename T>
void apply_limit_offset(std::vector<T>& rows, bool has_limit, std::int64_t limit,
                        bool has_offset, std::int64_t offset) {
    const std::size_t skip =
        has_offset ? static_cast<std::size_t>(std::max<std::int64_t>(0, offset)) : 0;
    if (skip >= rows.size()) {
        rows.clear();
        return;
    }
    if (skip > 0) {
        rows.erase(rows.begin(), rows.begin() + static_cast<std::ptrdiff_t>(skip));
    }
    if (has_limit) {
        const std::size_t keep = static_cast<std::size_t>(std::max<std::int64_t>(0, limit));
        if (rows.size() > keep) {
            rows.resize(keep);
        }
    }
}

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

/// Запомнить параметры последнего запроса.
void Database::record_query(double seconds, std::uint32_t pages_read, std::uint64_t rows,
                            std::string plan) {
    last_query_seconds_ = seconds;
    last_pages_read_ = pages_read;
    last_rows_ = rows;
    last_plan_ = std::move(plan);
}

/// Выполнить DDL.
Result<exec::DdlResult> Database::execute_ddl(const sql::Statement& statement) {
    if (statement.kind() == sql::StatementKind::CreateIndex) {
        const auto& create = static_cast<const sql::CreateIndexStmt&>(statement);
        auto table = catalog_.find_table(create.table);
        if (!table.ok()) {
            return table.status();
        }
        const auto column = table.value()->schema.index_of(create.column);
        if (!column.has_value()) {
            return Status::error(StatusCode::ColumnNotFound,
                                 std::format("колонка \"{}\" не найдена в таблице \"{}\"",
                                             create.column, create.table));
        }
        if (catalog_.index_name_exists(create.index_name)) {
            return Status::error(StatusCode::IndexAlreadyExists,
                                 std::format("индекс \"{}\" уже существует",
                                             create.index_name));
        }

        const TypeId key_type = table.value()->schema.at(*column).type;
        auto root = BPlusTree::create(*buffer_pool_, key_type);
        if (!root.ok()) {
            return root.status();
        }

        IndexInfo info;
        info.name = create.index_name;
        info.column = table.value()->schema.at(*column).name;
        info.root_page_id = root.value();
        info.unique = create.unique;
        const Status added = catalog_.create_index(table.value()->name, info);
        if (!added.ok()) {
            (void)buffer_pool_->delete_page(info.root_page_id);
            return added;
        }
        catalog_dirty_ = true;

        auto heap = table_heap(create.table);
        if (!heap.ok()) {
            return heap.status();
        }
        auto scan = heap.value()->scan();
        if (!scan.ok()) {
            return scan.status();
        }

        BPlusTree tree(*buffer_pool_, info.root_page_id, key_type, info.unique);
        for (const StoredTuple& stored : scan.value().tuples) {
            auto values = decode_row(table.value()->schema, stored.data);
            if (!values.ok()) {
                return values.status();
            }
            const Value& key = values.value()[*column];
            if (key.is_null()) {
                continue;
            }
            const Status inserted = tree.insert(key, stored.rid);
            if (!inserted.ok()) {
                auto ids = tree.page_ids();
                if (ids.ok()) {
                    for (const std::uint32_t page_id : ids.value()) {
                        (void)buffer_pool_->delete_page(page_id);
                    }
                }
                (void)catalog_.drop_index(table.value()->name, create.index_name);
                (void)save_catalog();
                return inserted;
            }
        }
        if (tree.root_page_id() != info.root_page_id) {
            const Status updated = catalog_.set_index_root(table.value()->name,
                                                           create.index_name,
                                                           tree.root_page_id());
            if (!updated.ok()) {
                return updated;
            }
        }
        const Status saved = save_catalog();
        if (!saved.ok()) {
            return saved;
        }
        return exec::DdlResult{
            std::format("CREATE INDEX {}  ·  колонка {}  ·  {}", create.index_name,
                        info.column, create.unique ? "уникальный" : "обычный"),
            ""};
    }

    if (statement.kind() == sql::StatementKind::DropIndex) {
        const auto& drop = static_cast<const sql::DropIndexStmt&>(statement);
        auto found = catalog_.find_index_by_name(drop.index_name);
        if (!found.ok()) {
            return found.status();
        }
        const std::string table_name = found.value().first;
        const IndexInfo info = *found.value().second;
        auto table = catalog_.find_table(table_name);
        if (!table.ok()) {
            return table.status();
        }
        const auto column = table.value()->schema.index_of(info.column);
        if (!column.has_value()) {
            return Status::error(StatusCode::ColumnNotFound,
                                 std::format("колонка \"{}\" не найдена", info.column));
        }

        BPlusTree tree(*buffer_pool_, info.root_page_id,
                       table.value()->schema.at(*column).type, info.unique);
        auto ids = tree.page_ids();
        if (!ids.ok()) {
            return ids.status();
        }
        const Status dropped = catalog_.drop_index(table_name, info.name);
        if (!dropped.ok()) {
            return dropped;
        }
        for (const std::uint32_t page_id : ids.value()) {
            const Status deleted = buffer_pool_->delete_page(page_id);
            if (!deleted.ok()) {
                return deleted;
            }
        }
        catalog_dirty_ = true;
        const Status saved = save_catalog();
        if (!saved.ok()) {
            return saved;
        }
        return exec::DdlResult{std::format("DROP INDEX {}  ·  таблица {}", info.name,
                                           table_name),
                               ""};
    }

    if (statement.kind() == sql::StatementKind::DropTable) {
        const auto& drop = static_cast<const sql::DropTableStmt&>(statement);
        auto table = catalog_.find_table(drop.table);
        if (!table.ok()) {
            return table.status();
        }

        std::vector<std::uint32_t> pages;
        auto heap = table_heap(drop.table);
        if (heap.ok()) {
            auto ids = heap.value()->page_ids();
            if (!ids.ok()) {
                return ids.status();
            }
            pages = std::move(ids).value();
        }
        for (const IndexInfo& index : table.value()->indexes) {
            const auto column = table.value()->schema.index_of(index.column);
            if (!column.has_value()) {
                continue;
            }
            BPlusTree tree(*buffer_pool_, index.root_page_id,
                           table.value()->schema.at(*column).type, index.unique);
            auto ids = tree.page_ids();
            if (!ids.ok()) {
                return ids.status();
            }
            pages.insert(pages.end(), ids.value().begin(), ids.value().end());
        }

        auto result = exec::execute_ddl(catalog_, statement);
        if (!result.ok()) {
            return result.status();
        }
        for (const std::uint32_t page_id : pages) {
            const Status deleted = buffer_pool_->delete_page(page_id);
            if (!deleted.ok()) {
                return deleted;
            }
        }
        heaps_.erase(table_key(drop.table));
        catalog_dirty_ = true;

        const Status saved = save_catalog();
        if (!saved.ok()) {
            return saved;
        }
        return result;
    }

    auto result = exec::execute_ddl(catalog_, statement);
    if (!result.ok()) {
        return result.status();
    }

    if (statement.kind() == sql::StatementKind::CreateTable) {
        const auto& create = static_cast<const sql::CreateTableStmt&>(statement);
        auto table = catalog_.find_table(create.table);
        if (!table.ok()) {
            return table.status();
        }

        std::uint32_t first_page = kInvalidPageId;
        auto page = buffer_pool_->new_page(first_page);
        if (!page.ok()) {
            return page.status();
        }
        SlottedPage slotted(*page.value());
        slotted.init(PageType::TableData, first_page);
        const Status unpinned = buffer_pool_->unpin_page(first_page, true);
        if (!unpinned.ok()) {
            return unpinned;
        }

        const Status assigned = catalog_.set_first_page_id(table.value()->name, first_page);
        if (!assigned.ok()) {
            return assigned;
        }
        auto heap = std::make_unique<TableHeap>(*buffer_pool_, first_page);
        if (!heap->init_status().ok()) {
            return heap->init_status();
        }
        heaps_[table_key(table.value()->name)] = std::move(heap);
        catalog_dirty_ = true;

        for (const Column& column : table.value()->schema.columns()) {
            if (!column.primary_key && !column.unique) {
                continue;
            }
            auto root = BPlusTree::create(*buffer_pool_, column.type);
            if (!root.ok()) {
                return root.status();
            }
            IndexInfo info;
            info.name = std::format("idx_{}_{}", to_lower_ascii(table.value()->name),
                                    to_lower_ascii(column.name));
            info.column = column.name;
            info.root_page_id = root.value();
            info.unique = true;
            const Status added = catalog_.create_index(table.value()->name, info);
            if (!added.ok()) {
                (void)buffer_pool_->delete_page(info.root_page_id);
                return added;
            }
        }

        const Status saved = save_catalog();
        if (!saved.ok()) {
            return saved;
        }
    }

    return result;
}

/// Привести значения строки к типам схемы и проверить ограничения.
Result<std::vector<Value>> Database::validate_row(const Schema& schema,
                                                  std::vector<Value> values) const {
    if (values.size() != schema.size()) {
        return Status::error(StatusCode::InvalidArgument,
                             std::format("ожидалось {} значений, получено {}", schema.size(),
                                         values.size()));
    }

    for (std::size_t i = 0; i < schema.size(); ++i) {
        const Column& column = schema.at(i);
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
    return values;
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
    }

    auto validated = validate_row(schema, std::move(values));
    if (!validated.ok()) {
        return validated.status();
    }
    return TupleCodec::encode(schema, validated.value());
}

/// Проверить уникальные индексы строки.
Status Database::check_unique_indexes(const TableInfo& table, const std::vector<Value>& row,
                                      const RID* ignore_rid) {
    for (const IndexInfo& index : table.indexes) {
        if (!index.unique) {
            continue;
        }
        const auto column = table.schema.index_of(index.column);
        if (!column.has_value()) {
            return Status::error(StatusCode::ColumnNotFound,
                                 std::format("колонка индекса \"{}\" не найдена", index.name));
        }
        const Value& key = row[*column];
        if (key.is_null()) {
            continue;
        }
        BPlusTree tree(*buffer_pool_, index.root_page_id, table.schema.at(*column).type, true);
        auto found = tree.find(key);
        if (!found.ok()) {
            return found.status();
        }
        if (!found.value().has_value()) {
            continue;
        }
        if (ignore_rid != nullptr && found.value()->page_id == ignore_rid->page_id &&
            found.value()->slot == ignore_rid->slot) {
            continue;
        }
        return Status::error(StatusCode::UniqueConstraintViolation,
                             std::format("нарушение уникальности индекса \"{}\": значение {} уже "
                                         "существует",
                                         index.name, key.to_string()));
    }
    return Status::success();
}

/// Добавить строку во все индексы.
Status Database::insert_into_indexes(const TableInfo& table, const std::vector<Value>& row,
                                     RID rid) {
    for (const IndexInfo& index : table.indexes) {
        const auto column = table.schema.index_of(index.column);
        if (!column.has_value()) {
            return Status::error(StatusCode::ColumnNotFound,
                                 std::format("колонка индекса \"{}\" не найдена", index.name));
        }
        const Value& key = row[*column];
        if (key.is_null()) {
            continue;
        }
        const std::uint32_t old_root = index.root_page_id;
        BPlusTree tree(*buffer_pool_, old_root, table.schema.at(*column).type, index.unique);
        const Status inserted = tree.insert(key, rid);
        if (!inserted.ok()) {
            return inserted;
        }
        if (tree.root_page_id() != old_root) {
            const Status updated =
                catalog_.set_index_root(table.name, index.name, tree.root_page_id());
            if (!updated.ok()) {
                return updated;
            }
            catalog_dirty_ = true;
        }
    }
    return Status::success();
}

/// Удалить строку из всех индексов.
Status Database::remove_from_indexes(const TableInfo& table, const std::vector<Value>& row,
                                     RID rid) {
    for (const IndexInfo& index : table.indexes) {
        const auto column = table.schema.index_of(index.column);
        if (!column.has_value()) {
            return Status::error(StatusCode::ColumnNotFound,
                                 std::format("колонка индекса \"{}\" не найдена", index.name));
        }
        const Value& key = row[*column];
        if (key.is_null()) {
            continue;
        }
        const std::uint32_t old_root = index.root_page_id;
        BPlusTree tree(*buffer_pool_, old_root, table.schema.at(*column).type, index.unique);
        const Status removed = tree.remove(key, rid);
        if (!removed.ok()) {
            return removed;
        }
        if (tree.root_page_id() != old_root) {
            const Status updated =
                catalog_.set_index_root(table.name, index.name, tree.root_page_id());
            if (!updated.ok()) {
                return updated;
            }
            catalog_dirty_ = true;
        }
    }
    return Status::success();
}

/// Сохранить корни индексов (после операций над деревом).
Status Database::sync_index_roots(const TableInfo& table) {
    (void)table;
    return Status::success();
}

/// Выполнить INSERT.
Result<exec::InsertResult> Database::execute_insert(const sql::InsertStmt& statement) {
    const auto start = std::chrono::steady_clock::now();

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
    std::vector<Row> prepared_values;
    encoded.reserve(statement.rows.size());
    prepared_values.reserve(statement.rows.size());
    for (const std::vector<sql::ExprPtr>& row : statement.rows) {
        auto prepared = prepare_row(schema, targets, row);
        if (!prepared.ok()) {
            return prepared.status();
        }
        auto values = decode_row(schema, prepared.value());
        if (!values.ok()) {
            return values.status();
        }
        encoded.push_back(std::move(prepared).value());
        prepared_values.push_back(std::move(values).value());
    }

    std::vector<std::unordered_set<std::string>> seen_keys(table.value()->indexes.size());
    for (std::size_t i = 0; i < prepared_values.size(); ++i) {
        const Status unique = check_unique_indexes(*table.value(), prepared_values[i]);
        if (!unique.ok()) {
            return unique;
        }
        for (std::size_t index_number = 0; index_number < table.value()->indexes.size();
             ++index_number) {
            const IndexInfo& index = table.value()->indexes[index_number];
            if (!index.unique) {
                continue;
            }
            const auto column = schema.index_of(index.column);
            if (!column.has_value()) {
                continue;
            }
            const Value& key = prepared_values[i][*column];
            if (key.is_null()) {
                continue;
            }
            if (!seen_keys[index_number].insert(value_key(key)).second) {
                return Status::error(
                    StatusCode::UniqueConstraintViolation,
                    std::format("нарушение уникальности индекса \"{}\": значение {} уже "
                                "существует в этом INSERT",
                                index.name, key.to_string()));
            }
        }
    }

    std::size_t inserted = 0;
    for (std::size_t i = 0; i < encoded.size(); ++i) {
        auto rid = heap.value()->insert_tuple(encoded[i]);
        if (!rid.ok()) {
            return rid.status();
        }
        const Status indexed = insert_into_indexes(*table.value(), prepared_values[i], rid.value());
        if (!indexed.ok()) {
            return indexed;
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

    const double seconds =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    record_query(seconds, 0, inserted, std::format("Insert {} ({})", name, inserted));

    return exec::InsertResult{inserted, std::format("INSERT {}  ·  строк вставлено {}", name,
                                                    inserted)};
}

/// Выполнить SELECT.
Result<exec::SelectResult> Database::execute_select(const sql::SelectStmt& statement) {
    const auto start = std::chrono::steady_clock::now();

    if (!statement.has_from) {
        Schema empty_schema;
        RowContext context{&empty_schema, "", ""};

        if (statement.where != nullptr) {
            const Status bound = Binder::bind_where(statement.where.get(), context);
            if (!bound.ok()) {
                return bound;
            }
        }
        if (statement.distinct) {
            return Status::error(StatusCode::NotImplemented,
                                 "DISTINCT без FROM не поддерживается");
        }

        Row row;
        exec::SelectResult result;
        if (statement.where != nullptr) {
            auto matched = matches_where(statement.where.get(), row, context);
            if (!matched.ok()) {
                return matched.status();
            }
            if (!matched.value()) {
                result.summary = "SELECT  ·  0 строк  ·  без FROM";
                record_query(0.0, 0, 0, result.summary);
                return result;
            }
        }

        for (const sql::SelectItem& item : statement.items) {
            if (item.star || item.expr == nullptr) {
                return Status::error(StatusCode::InvalidArgument,
                                     "SELECT * требует FROM");
            }
            const Status bound = Binder::bind_expression(*item.expr, context);
            if (!bound.ok()) {
                return bound;
            }
            auto value = evaluate_expression(*item.expr, row, context);
            if (!value.ok()) {
                return value.status();
            }
            row.push_back(std::move(value).value());
            result.headers.push_back(select_header(item));
        }

        std::vector<ProjectedRow> projected;
        projected.push_back(ProjectedRow{std::move(row), {}});
        if (!statement.order_by.empty()) {
            for (const sql::OrderByItem& item : statement.order_by) {
                const Status bound = Binder::bind_expression(*item.expr, context);
                if (!bound.ok()) {
                    return bound;
                }
                auto key = evaluate_expression(*item.expr, projected[0].values, context);
                if (!key.ok()) {
                    return key.status();
                }
                projected[0].sort_keys.push_back(std::move(key).value());
            }
        }
        apply_limit_offset(projected, statement.has_limit, statement.limit, statement.has_offset,
                           statement.offset);

        if (!projected.empty()) {
            result.rows.push_back(std::move(projected[0].values));
        }
        result.summary = "SELECT  ·  1 строка  ·  без FROM";
        const double seconds =
            std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        record_query(seconds, 0, result.rows.size(), result.summary);
        return result;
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
    RowContext context{&schema, table.value()->name, statement.from_alias};

    const Status where_bound = Binder::bind_where(statement.where.get(), context);
    if (!where_bound.ok()) {
        return where_bound;
    }

    const bool has_function = std::any_of(
        statement.items.begin(), statement.items.end(), [](const sql::SelectItem& item) {
            return item.expr != nullptr && item.expr->kind() == sql::ExprKind::FunctionCall;
        });

    if (has_function) {
        if (statement.distinct) {
            return Status::error(StatusCode::NotImplemented,
                                 "COUNT(DISTINCT ...) появится позже");
        }
        if (!statement.order_by.empty()) {
            return Status::error(StatusCode::NotImplemented,
                                 "ORDER BY вместе с COUNT пока не поддерживается");
        }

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
            const Status bound = Binder::bind_expression(call, context);
            if (!bound.ok()) {
                return bound;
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
        std::uint64_t matched_rows = 0;

        for (const StoredTuple& stored : scan.value().tuples) {
            auto values = decode_row(schema, stored.data);
            if (!values.ok()) {
                return values.status();
            }
            auto matched = matches_where(statement.where.get(), values.value(), context);
            if (!matched.ok()) {
                return matched.status();
            }
            if (!matched.value()) {
                continue;
            }
            ++matched_rows;
            if (!needs_decode) {
                for (std::uint64_t& total : totals) {
                    ++total;
                }
                continue;
            }
            for (std::size_t i = 0; i < counts.size(); ++i) {
                if (counts[i].star || !values.value()[counts[i].column].is_null()) {
                    ++totals[i];
                }
            }
        }

        exec::SelectResult result;
        Row row;
        for (std::size_t i = 0; i < counts.size(); ++i) {
            result.headers.push_back(counts[i].header);
            row.push_back(Value::make_bigint(static_cast<std::int64_t>(totals[i])));
        }
        result.rows.push_back(std::move(row));

        std::vector<Row> limited = std::move(result.rows);
        apply_limit_offset(limited, statement.has_limit, statement.limit, statement.has_offset,
                           statement.offset);
        result.rows = std::move(limited);
        result.summary = std::format("SELECT  ·  строк: {}  ·  SeqScan  ·  страниц: {}",
                                     result.rows.size(), scan.value().pages_read);
        const double seconds =
            std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        record_query(seconds, scan.value().pages_read, matched_rows, result.summary);
        return result;
    }

    std::vector<OutputColumn> columns;
    std::unordered_map<std::string, const sql::Expr*> aliases;

    if (statement.items.size() == 1 && statement.items.front().star) {
        columns.reserve(schema.size());
        for (std::size_t i = 0; i < schema.size(); ++i) {
            columns.push_back(OutputColumn{nullptr, i, schema.at(i).name});
        }
    } else {
        for (const sql::SelectItem& item : statement.items) {
            if (item.star) {
                return Status::error(StatusCode::NotImplemented,
                                     "SELECT * нельзя смешивать с другими выражениями");
            }
            if (item.expr == nullptr) {
                return Status::error(StatusCode::Internal, "пустое выражение SELECT");
            }
            const Status bound = Binder::bind_expression(*item.expr, context);
            if (!bound.ok()) {
                return bound;
            }
            columns.push_back(OutputColumn{item.expr.get(), std::nullopt, select_header(item)});
            if (!item.alias.empty()) {
                aliases[to_lower_ascii(item.alias)] = item.expr.get();
            }
        }
    }

    std::vector<SortKey> sort_keys;
    sort_keys.reserve(statement.order_by.size());
    for (const sql::OrderByItem& item : statement.order_by) {
        const sql::Expr* expression = item.expr.get();
        if (item.expr->kind() == sql::ExprKind::ColumnRef) {
            const auto& reference = static_cast<const sql::ColumnRefExpr&>(*item.expr);
            if (reference.table.empty()) {
                const auto found = aliases.find(to_lower_ascii(reference.name));
                if (found != aliases.end()) {
                    expression = found->second;
                }
            }
        }
        const Status bound = Binder::bind_expression(*expression, context);
        if (!bound.ok()) {
            return bound;
        }
        sort_keys.push_back(SortKey{expression, item.descending});
    }

    std::vector<StoredTuple> tuples;
    std::uint32_t pages_read = 0;
    std::string scan_label = "SeqScan";

    const std::optional<IndexPredicate> predicate =
        make_index_predicate(*table.value(), statement.where.get());
    if (predicate.has_value()) {
        const Column& key_column = schema.at(predicate->column);
        BPlusTree tree(*buffer_pool_, predicate->index->root_page_id, key_column.type,
                       predicate->index->unique);
        auto rids = tree.range(predicate->has_low ? &predicate->low : nullptr,
                               predicate->has_high ? &predicate->high : nullptr);
        if (!rids.ok()) {
            return rids.status();
        }
        tuples.reserve(rids.value().size());
        for (const RID& rid : rids.value()) {
            auto bytes = heap.value()->get_tuple(rid);
            if (!bytes.ok()) {
                if (bytes.status().code() == StatusCode::PageNotFound) {
                    continue;
                }
                return bytes.status();
            }
            tuples.push_back(StoredTuple{rid, std::move(bytes).value()});
        }
        pages_read = static_cast<std::uint32_t>(tuples.size());
        scan_label = std::format("IndexScan {} using {}", table.value()->name,
                                 predicate->index->name);
    } else {
        auto scan = heap.value()->scan();
        if (!scan.ok()) {
            return scan.status();
        }
        tuples = std::move(scan.value().tuples);
        pages_read = scan.value().pages_read;
    }

    std::vector<ProjectedRow> projected;
    projected.reserve(tuples.size());
    std::unordered_set<std::string> seen;

    for (const StoredTuple& stored : tuples) {
        auto source = decode_row(schema, stored.data);
        if (!source.ok()) {
            return source.status();
        }
        auto matched = matches_where(statement.where.get(), source.value(), context);
        if (!matched.ok()) {
            return matched.status();
        }
        if (!matched.value()) {
            continue;
        }

        Row output;
        output.reserve(columns.size());
        for (const OutputColumn& column : columns) {
            if (column.column.has_value()) {
                output.push_back(source.value()[*column.column]);
            } else {
                auto value = evaluate_expression(*column.expression, source.value(), context);
                if (!value.ok()) {
                    return value.status();
                }
                output.push_back(std::move(value).value());
            }
        }

        if (statement.distinct) {
            const std::string key = row_key(output);
            if (!seen.insert(key).second) {
                continue;
            }
        }

        std::vector<Value> keys;
        keys.reserve(sort_keys.size());
        for (const SortKey& sort_key : sort_keys) {
            auto value = evaluate_expression(*sort_key.expression, source.value(), context);
            if (!value.ok()) {
                return value.status();
            }
            keys.push_back(std::move(value).value());
        }
        projected.push_back(ProjectedRow{std::move(output), std::move(keys)});
    }

    if (!sort_keys.empty()) {
        std::stable_sort(projected.begin(), projected.end(),
                         [&](const ProjectedRow& left, const ProjectedRow& right) {
                             for (std::size_t i = 0; i < sort_keys.size(); ++i) {
                                 const int cmp = compare_sort_values(left.sort_keys[i],
                                                                     right.sort_keys[i]);
                                 if (cmp != 0) {
                                     return sort_keys[i].descending ? cmp > 0 : cmp < 0;
                                 }
                             }
                             return false;
                         });
    }

    apply_limit_offset(projected, statement.has_limit, statement.limit, statement.has_offset,
                       statement.offset);

    exec::SelectResult result;
    result.headers.reserve(columns.size());
    for (const OutputColumn& column : columns) {
        result.headers.push_back(column.header);
    }
    result.rows.reserve(projected.size());
    for (ProjectedRow& row : projected) {
        result.rows.push_back(std::move(row.values));
    }

    result.summary = std::format("SELECT  ·  строк: {}  ·  {}  ·  страниц: {}",
                                 result.rows.size(), scan_label, pages_read);
    const double seconds =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    record_query(seconds, pages_read, result.rows.size(), result.summary);
    return result;
}

/// Выполнить UPDATE.
Result<exec::UpdateResult> Database::execute_update(const sql::UpdateStmt& statement) {
    const auto start = std::chrono::steady_clock::now();

    auto table = catalog_.find_table(statement.table);
    if (!table.ok()) {
        return table.status();
    }
    auto heap = table_heap(statement.table);
    if (!heap.ok()) {
        return heap.status();
    }

    const Schema& schema = table.value()->schema;
    RowContext context{&schema, table.value()->name, ""};

    const Status where_bound = Binder::bind_where(statement.where.get(), context);
    if (!where_bound.ok()) {
        return where_bound;
    }

    std::vector<std::size_t> targets;
    std::vector<const sql::Expr*> expressions;
    targets.reserve(statement.assignments.size());
    expressions.reserve(statement.assignments.size());
    for (const sql::UpdateAssignment& assignment : statement.assignments) {
        const auto index = schema.index_of(assignment.column);
        if (!index.has_value()) {
            return Status::error(
                StatusCode::ColumnNotFound,
                std::format("колонка \"{}\" не найдена в таблице \"{}\"", assignment.column,
                            table.value()->name));
        }
        if (std::find(targets.begin(), targets.end(), *index) != targets.end()) {
            return Status::error(StatusCode::InvalidArgument,
                                 std::format("колонка \"{}\" указана в SET дважды",
                                             assignment.column));
        }
        const Status bound = Binder::bind_expression(*assignment.value, context);
        if (!bound.ok()) {
            return bound;
        }
        targets.push_back(*index);
        expressions.push_back(assignment.value.get());
    }

    auto scan = heap.value()->scan();
    if (!scan.ok()) {
        return scan.status();
    }

    struct PendingUpdate {
        RID old_rid;
        RID new_rid;
        Row old_values;
        Row new_values;
        std::vector<std::uint8_t> data;
    };
    std::vector<PendingUpdate> pending;

    for (const StoredTuple& stored : scan.value().tuples) {
        auto source = decode_row(schema, stored.data);
        if (!source.ok()) {
            return source.status();
        }
        auto matched = matches_where(statement.where.get(), source.value(), context);
        if (!matched.ok()) {
            return matched.status();
        }
        if (!matched.value()) {
            continue;
        }

        Row old_values = source.value();
        Row values = old_values;
        for (std::size_t i = 0; i < targets.size(); ++i) {
            auto value = evaluate_expression(*expressions[i], source.value(), context);
            if (!value.ok()) {
                return value.status();
            }
            values[targets[i]] = std::move(value).value();
        }

        auto validated = validate_row(schema, std::move(values));
        if (!validated.ok()) {
            return validated.status();
        }
        Row new_values = validated.value();
        const Status unique = check_unique_indexes(*table.value(), new_values, &stored.rid);
        if (!unique.ok()) {
            return unique;
        }
        auto encoded = TupleCodec::encode(schema, new_values);
        if (!encoded.ok()) {
            return encoded.status();
        }
        pending.push_back(PendingUpdate{stored.rid, RID{}, std::move(old_values),
                                        std::move(new_values), std::move(encoded).value()});
    }

    for (PendingUpdate& update : pending) {
        const Status removed = remove_from_indexes(*table.value(), update.old_values,
                                                   update.old_rid);
        if (!removed.ok()) {
            return removed;
        }
        const Status deleted = heap.value()->delete_tuple(update.old_rid);
        if (!deleted.ok()) {
            return deleted;
        }
        auto inserted = heap.value()->insert_tuple(update.data);
        if (!inserted.ok()) {
            return inserted.status();
        }
        update.new_rid = inserted.value();
        const Status indexed = insert_into_indexes(*table.value(), update.new_values,
                                                   update.new_rid);
        if (!indexed.ok()) {
            return indexed;
        }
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

    const std::size_t updated = pending.size();
    const double seconds =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    record_query(seconds, scan.value().pages_read, updated,
                 std::format("Update {} ({})", name, updated));
    return exec::UpdateResult{updated,
                              std::format("UPDATE {}  ·  строк обновлено {}", name, updated)};
}

/// Выполнить DELETE.
Result<exec::DeleteResult> Database::execute_delete(const sql::DeleteStmt& statement) {
    const auto start = std::chrono::steady_clock::now();

    auto table = catalog_.find_table(statement.table);
    if (!table.ok()) {
        return table.status();
    }
    auto heap = table_heap(statement.table);
    if (!heap.ok()) {
        return heap.status();
    }

    const Schema& schema = table.value()->schema;
    RowContext context{&schema, table.value()->name, ""};

    const Status where_bound = Binder::bind_where(statement.where.get(), context);
    if (!where_bound.ok()) {
        return where_bound;
    }

    auto scan = heap.value()->scan();
    if (!scan.ok()) {
        return scan.status();
    }

    struct DeleteTarget {
        RID rid;
        Row values;
    };
    std::vector<DeleteTarget> targets;
    for (const StoredTuple& stored : scan.value().tuples) {
        auto source = decode_row(schema, stored.data);
        if (!source.ok()) {
            return source.status();
        }
        auto matched = matches_where(statement.where.get(), source.value(), context);
        if (!matched.ok()) {
            return matched.status();
        }
        if (matched.value()) {
            targets.push_back(DeleteTarget{stored.rid, std::move(source).value()});
        }
    }

    for (const DeleteTarget& target : targets) {
        const Status removed = remove_from_indexes(*table.value(), target.values, target.rid);
        if (!removed.ok()) {
            return removed;
        }
        const Status deleted = heap.value()->delete_tuple(target.rid);
        if (!deleted.ok()) {
            return deleted;
        }
    }

    const std::size_t removed = targets.size();
    const double seconds =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    record_query(seconds, scan.value().pages_read, removed,
                 std::format("Delete {} ({})", table.value()->name, removed));
    return exec::DeleteResult{removed,
                              std::format("DELETE {}  ·  строк удалено {}", table.value()->name,
                                          removed)};
}

/// Построить план выполнения.
Result<std::string> Database::explain(const sql::Statement& statement) {
    switch (statement.kind()) {
        case sql::StatementKind::Select: {
            const auto& select = static_cast<const sql::SelectStmt&>(statement);
            if (!select.has_from) {
                return std::string{"Project (без FROM)\n"};
            }

            auto table = catalog_.find_table(select.from_table);
            if (!table.ok()) {
                return table.status();
            }
            RowContext context{&table.value()->schema, table.value()->name, select.from_alias};
            const Status bound = Binder::bind_where(select.where.get(), context);
            if (!bound.ok()) {
                return bound;
            }
            const std::optional<IndexPredicate> predicate =
                make_index_predicate(*table.value(), select.where.get());
            for (const sql::SelectItem& item : select.items) {
                if (!item.star && item.expr != nullptr) {
                    const Status item_bound = Binder::bind_expression(*item.expr, context);
                    if (!item_bound.ok()) {
                        return item_bound;
                    }
                }
            }
            for (const sql::OrderByItem& item : select.order_by) {
                const Status order_bound = Binder::bind_expression(*item.expr, context);
                if (!order_bound.ok()) {
                    return order_bound;
                }
            }

            std::string plan;
            std::size_t level = 0;
            if (select.has_limit || select.has_offset) {
                plan += plan_line(level++, std::format("Limit {} Offset {}",
                                                       select.has_limit ? select.limit : -1,
                                                       select.has_offset ? select.offset : 0));
            }
            if (!select.order_by.empty()) {
                plan += plan_line(level++, order_by_text(select.order_by));
            }
            if (select.distinct) {
                plan += plan_line(level++, "Distinct");
            }

            const bool has_count = std::any_of(
                select.items.begin(), select.items.end(), [](const sql::SelectItem& item) {
                    return item.expr != nullptr &&
                           item.expr->kind() == sql::ExprKind::FunctionCall;
                });
            if (has_count) {
                std::string aggregates = "Aggregate [";
                for (std::size_t i = 0; i < select.items.size(); ++i) {
                    if (i > 0) {
                        aggregates += ", ";
                    }
                    aggregates += select_header(select.items[i]);
                }
                aggregates += ']';
                plan += plan_line(level++, aggregates);
            } else {
                std::string project = "Project [";
                for (std::size_t i = 0; i < select.items.size(); ++i) {
                    if (i > 0) {
                        project += ", ";
                    }
                    project += select_header(select.items[i]);
                }
                project += ']';
                plan += plan_line(level++, project);
            }

            if (select.where != nullptr) {
                plan += plan_line(level++, "Filter (" + format_expression(*select.where) + ")");
            }
            if (predicate.has_value()) {
                plan += plan_line(level, std::format("IndexScan {} using {}",
                                                     table.value()->name,
                                                     predicate->index->name));
            } else {
                plan += plan_line(level, "SeqScan " + table.value()->name);
            }
            return plan;
        }

        case sql::StatementKind::Update: {
            const auto& update = static_cast<const sql::UpdateStmt&>(statement);
            auto table = catalog_.find_table(update.table);
            if (!table.ok()) {
                return table.status();
            }
            RowContext context{&table.value()->schema, table.value()->name, ""};
            const Status bound = Binder::bind_where(update.where.get(), context);
            if (!bound.ok()) {
                return bound;
            }
            std::string plan = plan_line(0, "Update " + table.value()->name);
            if (update.where != nullptr) {
                plan += plan_line(1, "Filter (" + format_expression(*update.where) + ")");
            }
            plan += plan_line(update.where != nullptr ? 2 : 1, "SeqScan " + table.value()->name);
            return plan;
        }

        case sql::StatementKind::Delete: {
            const auto& remove = static_cast<const sql::DeleteStmt&>(statement);
            auto table = catalog_.find_table(remove.table);
            if (!table.ok()) {
                return table.status();
            }
            RowContext context{&table.value()->schema, table.value()->name, ""};
            const Status bound = Binder::bind_where(remove.where.get(), context);
            if (!bound.ok()) {
                return bound;
            }
            std::string plan = plan_line(0, "Delete " + table.value()->name);
            if (remove.where != nullptr) {
                plan += plan_line(1, "Filter (" + format_expression(*remove.where) + ")");
            }
            plan += plan_line(remove.where != nullptr ? 2 : 1, "SeqScan " + table.value()->name);
            return plan;
        }

        case sql::StatementKind::Insert: {
            const auto& insert = static_cast<const sql::InsertStmt&>(statement);
            return plan_line(0, std::format("Insert {} ({} строк)", insert.table,
                                            insert.rows.size()));
        }

        case sql::StatementKind::CreateTable:
            return std::string{"DDL CREATE TABLE\n"};
        case sql::StatementKind::DropTable:
            return std::string{"DDL DROP TABLE\n"};
        case sql::StatementKind::CreateIndex:
            return std::string{"DDL CREATE INDEX\n"};
        case sql::StatementKind::DropIndex:
            return std::string{"DDL DROP INDEX\n"};
        case sql::StatementKind::DescribeTable:
            return std::string{"DDL DESCRIBE\n"};
        case sql::StatementKind::Explain: {
            const auto& explain_statement = static_cast<const sql::ExplainStmt&>(statement);
            if (explain_statement.statement == nullptr) {
                return Status::error(StatusCode::Internal, "EXPLAIN без инструкции");
            }
            return explain(*explain_statement.statement);
        }
    }

    return Status::error(StatusCode::NotImplemented, "EXPLAIN для этой инструкции не поддержан");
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

/// Статистика БД и последнего запроса.
exec::DatabaseStats Database::stats() const {
    exec::DatabaseStats result;
    result.page_count = disk_->page_count();
    result.pool_size = buffer_pool_->pool_size();
    result.pages_in_cache = buffer_pool_->pages_in_cache();
    result.dirty_pages = buffer_pool_->dirty_pages();
    result.hits = buffer_pool_->hits();
    result.misses = buffer_pool_->misses();
    result.last_query_seconds = last_query_seconds_;
    result.last_pages_read = last_pages_read_;
    result.last_rows = last_rows_;
    result.last_plan = last_plan_;
    return result;
}

}  // namespace minidb
