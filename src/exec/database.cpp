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
#include "minidb/txn/write_ahead_log.hpp"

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

/// Снимает блокировки автозафиксации при выходе из области видимости.
class AutoLockRelease {
public:
    /// Запомнить менеджер, владельца и признак автозафиксации.
    AutoLockRelease(LockManager& locks, std::uint32_t holder, bool active) noexcept
        : locks_(locks), holder_(holder), active_(active) {}

    /// Освободить блокировки, если операция была автозафиксированной.
    ~AutoLockRelease() {
        if (active_) {
            (void)locks_.unlock_all(holder_);
        }
    }

    AutoLockRelease(const AutoLockRelease&) = delete;
    AutoLockRelease& operator=(const AutoLockRelease&) = delete;

private:
    LockManager& locks_;
    std::uint32_t holder_;
    bool active_;
};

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

/// Источник FROM/JOIN: таблица, heap, алиас и смещение в объединённой строке.
struct SourceInfo {
    const TableInfo* table = nullptr;
    TableHeap* heap = nullptr;
    std::string alias;
    std::size_t offset = 0;
    std::size_t width = 0;
};

/// Загрузить все живые строки таблицы.
Result<std::vector<Row>> load_rows(const TableInfo& table, TableHeap& heap,
                                   std::uint32_t& pages_read) {
    auto scan = heap.scan();
    if (!scan.ok()) {
        return scan.status();
    }
    std::vector<Row> rows;
    rows.reserve(scan.value().tuples.size());
    for (const StoredTuple& stored : scan.value().tuples) {
        auto decoded = decode_row(table.schema, stored.data);
        if (!decoded.ok()) {
            return decoded.status();
        }
        rows.push_back(std::move(decoded).value());
    }
    pages_read += scan.value().pages_read;
    return rows;
}

/// Имя агрегатной функции.
bool is_aggregate_call(std::string_view name) noexcept {
    return iequals(name, "COUNT") || iequals(name, "SUM") || iequals(name, "AVG") ||
           iequals(name, "MIN") || iequals(name, "MAX");
}

/// Собрать указатели на все агрегатные вызовы выражения.
Status collect_aggregate_calls(const sql::Expr* expression,
                               std::vector<const sql::FunctionCallExpr*>& calls,
                               bool inside_aggregate = false) {
    if (expression == nullptr) {
        return Status::success();
    }
    switch (expression->kind()) {
        case sql::ExprKind::Literal:
        case sql::ExprKind::ColumnRef:
            return Status::success();
        case sql::ExprKind::Unary:
            return collect_aggregate_calls(
                static_cast<const sql::UnaryExpr&>(*expression).operand.get(), calls,
                inside_aggregate);
        case sql::ExprKind::Binary: {
            const auto& binary = static_cast<const sql::BinaryExpr&>(*expression);
            Status left = collect_aggregate_calls(binary.left.get(), calls, inside_aggregate);
            if (!left.ok()) {
                return left;
            }
            return collect_aggregate_calls(binary.right.get(), calls, inside_aggregate);
        }
        case sql::ExprKind::IsNull:
            return collect_aggregate_calls(
                static_cast<const sql::IsNullExpr&>(*expression).operand.get(), calls,
                inside_aggregate);
        case sql::ExprKind::In: {
            const auto& in = static_cast<const sql::InExpr&>(*expression);
            Status operand = collect_aggregate_calls(in.operand.get(), calls, inside_aggregate);
            if (!operand.ok()) {
                return operand;
            }
            for (const sql::ExprPtr& value : in.values) {
                Status item = collect_aggregate_calls(value.get(), calls, inside_aggregate);
                if (!item.ok()) {
                    return item;
                }
            }
            return Status::success();
        }
        case sql::ExprKind::Between: {
            const auto& between = static_cast<const sql::BetweenExpr&>(*expression);
            Status operand =
                collect_aggregate_calls(between.operand.get(), calls, inside_aggregate);
            if (!operand.ok()) {
                return operand;
            }
            Status low = collect_aggregate_calls(between.low.get(), calls, inside_aggregate);
            if (!low.ok()) {
                return low;
            }
            return collect_aggregate_calls(between.high.get(), calls, inside_aggregate);
        }
        case sql::ExprKind::FunctionCall: {
            const auto& call = static_cast<const sql::FunctionCallExpr&>(*expression);
            const bool aggregate = is_aggregate_call(call.name);
            if (aggregate) {
                if (inside_aggregate) {
                    return Status::error(StatusCode::InvalidArgument,
                                         "вложенные агрегатные функции не поддерживаются");
                }
                if (std::find(calls.begin(), calls.end(), &call) == calls.end()) {
                    calls.push_back(&call);
                }
            }
            for (const sql::ExprPtr& argument : call.args) {
                Status status = collect_aggregate_calls(argument.get(), calls,
                                                        inside_aggregate || aggregate);
                if (!status.ok()) {
                    return status;
                }
            }
            return Status::success();
        }
    }
    return Status::success();
}

/// Есть ли в выражении агрегатная функция.
bool contains_aggregate(const sql::Expr* expression) {
    std::vector<const sql::FunctionCallExpr*> calls;
    return !collect_aggregate_calls(expression, calls).ok() || !calls.empty();
}

/// Ключ ссылки на колонку для проверки GROUP BY.
std::string column_reference_key(const sql::ColumnRefExpr& reference) {
    if (reference.table.empty()) {
        return to_lower_ascii(reference.name);
    }
    return to_lower_ascii(reference.table) + "." + to_lower_ascii(reference.name);
}

/// Собрать колонки, входящие в выражения GROUP BY.
void collect_column_keys(const sql::Expr* expression, std::unordered_set<std::string>& keys) {
    if (expression == nullptr) {
        return;
    }
    switch (expression->kind()) {
        case sql::ExprKind::Literal:
            return;
        case sql::ExprKind::ColumnRef: {
            const auto& reference = static_cast<const sql::ColumnRefExpr&>(*expression);
            keys.insert(to_lower_ascii(reference.name));
            keys.insert(column_reference_key(reference));
            return;
        }
        case sql::ExprKind::Unary:
            collect_column_keys(static_cast<const sql::UnaryExpr&>(*expression).operand.get(),
                                keys);
            return;
        case sql::ExprKind::Binary: {
            const auto& binary = static_cast<const sql::BinaryExpr&>(*expression);
            collect_column_keys(binary.left.get(), keys);
            collect_column_keys(binary.right.get(), keys);
            return;
        }
        case sql::ExprKind::IsNull:
            collect_column_keys(static_cast<const sql::IsNullExpr&>(*expression).operand.get(),
                                keys);
            return;
        case sql::ExprKind::In: {
            const auto& in = static_cast<const sql::InExpr&>(*expression);
            collect_column_keys(in.operand.get(), keys);
            for (const sql::ExprPtr& value : in.values) {
                collect_column_keys(value.get(), keys);
            }
            return;
        }
        case sql::ExprKind::Between: {
            const auto& between = static_cast<const sql::BetweenExpr&>(*expression);
            collect_column_keys(between.operand.get(), keys);
            collect_column_keys(between.low.get(), keys);
            collect_column_keys(between.high.get(), keys);
            return;
        }
        case sql::ExprKind::FunctionCall: {
            const auto& call = static_cast<const sql::FunctionCallExpr&>(*expression);
            for (const sql::ExprPtr& argument : call.args) {
                collect_column_keys(argument.get(), keys);
            }
            return;
        }
    }
}

/// Проверить, что неагрегированные колонки входят в GROUP BY.
Status validate_group_expression(const sql::Expr* expression,
                                 const std::unordered_set<std::string>& group_keys,
                                 bool inside_aggregate = false) {
    if (expression == nullptr) {
        return Status::success();
    }
    switch (expression->kind()) {
        case sql::ExprKind::Literal:
            return Status::success();
        case sql::ExprKind::ColumnRef: {
            if (inside_aggregate) {
                return Status::success();
            }
            const auto& reference = static_cast<const sql::ColumnRefExpr&>(*expression);
            if (group_keys.find(to_lower_ascii(reference.name)) != group_keys.end() ||
                group_keys.find(column_reference_key(reference)) != group_keys.end()) {
                return Status::success();
            }
            return Status::error(
                StatusCode::ColumnNotFound,
                std::format("колонка \"{}\" должна быть в GROUP BY или внутри агрегата",
                            column_reference_key(reference)));
        }
        case sql::ExprKind::Unary:
            return validate_group_expression(
                static_cast<const sql::UnaryExpr&>(*expression).operand.get(), group_keys,
                inside_aggregate);
        case sql::ExprKind::Binary: {
            const auto& binary = static_cast<const sql::BinaryExpr&>(*expression);
            Status left =
                validate_group_expression(binary.left.get(), group_keys, inside_aggregate);
            if (!left.ok()) {
                return left;
            }
            return validate_group_expression(binary.right.get(), group_keys, inside_aggregate);
        }
        case sql::ExprKind::IsNull:
            return validate_group_expression(
                static_cast<const sql::IsNullExpr&>(*expression).operand.get(), group_keys,
                inside_aggregate);
        case sql::ExprKind::In: {
            const auto& in = static_cast<const sql::InExpr&>(*expression);
            Status operand =
                validate_group_expression(in.operand.get(), group_keys, inside_aggregate);
            if (!operand.ok()) {
                return operand;
            }
            for (const sql::ExprPtr& value : in.values) {
                Status item =
                    validate_group_expression(value.get(), group_keys, inside_aggregate);
                if (!item.ok()) {
                    return item;
                }
            }
            return Status::success();
        }
        case sql::ExprKind::Between: {
            const auto& between = static_cast<const sql::BetweenExpr&>(*expression);
            Status operand =
                validate_group_expression(between.operand.get(), group_keys, inside_aggregate);
            if (!operand.ok()) {
                return operand;
            }
            Status low =
                validate_group_expression(between.low.get(), group_keys, inside_aggregate);
            if (!low.ok()) {
                return low;
            }
            return validate_group_expression(between.high.get(), group_keys, inside_aggregate);
        }
        case sql::ExprKind::FunctionCall: {
            const auto& call = static_cast<const sql::FunctionCallExpr&>(*expression);
            const bool aggregate = is_aggregate_call(call.name);
            for (const sql::ExprPtr& argument : call.args) {
                Status status = validate_group_expression(argument.get(), group_keys,
                                                          inside_aggregate || aggregate);
                if (!status.ok()) {
                    return status;
                }
            }
            return Status::success();
        }
    }
    return Status::success();
}

/// Ключ значения для hash join: числа сравниваются между типами.
std::string join_key(const Value& value) {
    if (value.is_null()) {
        return {};
    }
    if (is_numeric(value.type())) {
        return std::format("N:{:.17g}", value.as_double());
    }
    if (value.type() == TypeId::Bool) {
        return value.as_bool() ? "B:1" : "B:0";
    }
    if (value.type() == TypeId::Varchar) {
        return "V:" + value.as_varchar();
    }
    return "O:" + value.to_string();
}

/// Вычислить агрегат по группе строк.
Result<Value> compute_aggregate(const sql::FunctionCallExpr& call,
                                const std::vector<Row>& rows, const RowContext& context) {
    const bool count = iequals(call.name, "COUNT");
    if (call.star) {
        if (!count) {
            return Status::error(StatusCode::InvalidArgument,
                                 std::format("{} не принимает *", call.name));
        }
    } else if (call.args.size() != 1) {
        return Status::error(StatusCode::InvalidArgument,
                             std::format("{} ожидает один аргумент", call.name));
    }

    const bool sum = iequals(call.name, "SUM");
    const bool avg = iequals(call.name, "AVG");
    const bool min = iequals(call.name, "MIN");
    const bool max = iequals(call.name, "MAX");

    std::uint64_t count_rows = 0;
    std::uint64_t value_count = 0;
    bool any = false;
    bool use_double = false;
    double double_sum = 0.0;
    std::int64_t int_sum = 0;
    Value best;

    for (const Row& row : rows) {
        Value value;
        if (!call.star) {
            auto evaluated = evaluate_expression(*call.args[0], row, context);
            if (!evaluated.ok()) {
                return evaluated.status();
            }
            value = std::move(evaluated).value();
            if (value.is_null()) {
                continue;
            }
        }
        if (count) {
            ++count_rows;
            continue;
        }
        ++value_count;
        if (sum || avg) {
            if (!is_numeric(value.type())) {
                return Status::error(StatusCode::TypeMismatch,
                                     std::format("{} применим только к числам", call.name));
            }
            use_double = use_double || value.type() == TypeId::Double;
            double_sum += value.as_double();
            int_sum += value.type() == TypeId::Int
                           ? static_cast<std::int64_t>(value.as_int())
                           : value.as_bigint();
            any = true;
            continue;
        }
        if (min || max) {
            if (!any) {
                best = value;
                any = true;
                continue;
            }
            const std::strong_ordering ordering = value.total_order(best);
            if ((min && ordering < 0) || (max && ordering > 0)) {
                best = value;
            }
            continue;
        }
        return Status::error(StatusCode::NotImplemented,
                             std::format("агрегат {} не поддерживается", call.name));
    }

    if (count) {
        return Value::make_bigint(static_cast<std::int64_t>(count_rows));
    }
    if (!any) {
        return Value::null();
    }
    if (sum) {
        return use_double ? Value::make_double(double_sum)
                          : Value::make_bigint(int_sum);
    }
    if (avg) {
        return Value::make_double(double_sum / static_cast<double>(value_count));
    }
    return best;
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
    const Status recovered = database->recover_from_wal();
    if (!recovered.ok()) {
        return recovered;
    }
    database->buffer_pool_->attach_wal(database->wal_.get());
    const Status initialized = database->initialize_catalog();
    if (!initialized.ok()) {
        return initialized;
    }
    return database;
}

/// Закрыть БД: сохранить каталог и сбросить страницы.
Database::~Database() {
    if (txn_.active()) {
        // Активная транзакция при закрытии = имитация сбоя: страницы не
        // сбрасываются, журнал WAL остаётся для восстановления при старте.
        return;
    }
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

/// Путь к файлу журнала WAL.
std::string Database::wal_path() const {
    return disk_->path() + ".wal";
}

/// Сбросить страницы и заголовок на диск без сохранения каталога.
Status Database::flush_pages() {
    const Status flushed = buffer_pool_->flush_all();
    if (!flushed.ok()) {
        return flushed;
    }
    return disk_->flush();
}

/// Восстановить БД по журналу WAL при открытии.
Status Database::recover_from_wal() {
    auto opened = WriteAheadLog::open(wal_path(), false);
    if (!opened.ok()) {
        return opened.status();
    }
    wal_ = std::move(opened).value();

    auto records = wal_->read_all();
    if (!records.ok()) {
        return records.status();
    }
    const std::vector<WalRecord>& list = records.value();
    if (list.empty()) {
        return Status::success();
    }

    std::unordered_set<std::uint32_t> begun;
    std::unordered_set<std::uint32_t> committed;
    for (const WalRecord& record : list) {
        if (record.type == WalRecordType::Begin) {
            begun.insert(record.txn_id);
        } else if (record.type == WalRecordType::Commit) {
            committed.insert(record.txn_id);
        }
    }

    // Redo зафиксированных транзакций: применить образы «после».
    for (const WalRecord& record : list) {
        if (record.type != WalRecordType::PageUpdate) {
            continue;
        }
        if (committed.find(record.txn_id) == committed.end()) {
            continue;
        }
        const Status restored = disk_->restore_page(record.page_id, record.after);
        if (!restored.ok()) {
            return restored;
        }
    }

    // Undo незафиксированных транзакций: вернуть образы «до» в обратном порядке.
    for (auto it = list.rbegin(); it != list.rend(); ++it) {
        if (it->type != WalRecordType::PageUpdate) {
            continue;
        }
        if (begun.find(it->txn_id) == begun.end() ||
            committed.find(it->txn_id) != committed.end()) {
            continue;
        }
        const Status restored = disk_->restore_page(it->page_id, it->before);
        if (!restored.ok()) {
            return restored;
        }
    }

    const Status repaired = disk_->repair_header();
    if (!repaired.ok()) {
        return repaired;
    }
    return wal_->reset();
}

/// Начать транзакцию.
Status Database::begin_transaction() {
    std::lock_guard<std::recursive_mutex> guard(engine_mutex_);
    auto begun = txn_.begin();
    if (!begun.ok()) {
        return begun.status();
    }
    if (wal_ == nullptr) {
        auto opened = WriteAheadLog::open(wal_path(), true);
        if (!opened.ok()) {
            (void)txn_.rollback();
            return opened.status();
        }
        wal_ = std::move(opened).value();
        buffer_pool_->attach_wal(wal_.get());
    }
    const std::uint32_t txn_id = begun.value();
    const Status logged = wal_->log_begin(txn_id);
    if (!logged.ok()) {
        (void)txn_.rollback();
        return logged;
    }
    const Status synced = wal_->sync();
    if (!synced.ok()) {
        (void)txn_.rollback();
        return synced;
    }
    buffer_pool_->set_transaction(txn_id);
    txn_owner_ = std::this_thread::get_id();
    return Status::success();
}

/// Зафиксировать транзакцию.
Status Database::commit_transaction() {
    std::lock_guard<std::recursive_mutex> guard(engine_mutex_);
    if (!is_transaction_owner()) {
        return Status::error(StatusCode::NoActiveTransaction, "нет активной транзакции");
    }
    if (catalog_dirty_) {
        const Status saved = save_catalog();
        if (!saved.ok()) {
            return saved;
        }
    }

    const std::uint32_t txn_id = txn_.current_id();
    const Status logged = wal_->log_commit(txn_id);
    if (!logged.ok()) {
        return logged;
    }
    const Status synced = wal_->sync();
    if (!synced.ok()) {
        return synced;
    }

    const Status flushed = flush_pages();
    if (!flushed.ok()) {
        return flushed;
    }
    const Status cleared = wal_->reset();
    if (!cleared.ok()) {
        return cleared;
    }
    buffer_pool_->set_transaction(0);
    const Status committed = txn_.commit();
    if (committed.ok()) {
        (void)lock_manager_.unlock_all(txn_id);
        txn_owner_ = std::thread::id{};
    }
    return committed;
}

/// Откатить транзакцию.
Status Database::rollback_transaction() {
    std::lock_guard<std::recursive_mutex> guard(engine_mutex_);
    if (!is_transaction_owner()) {
        return Status::error(StatusCode::NoActiveTransaction, "нет активной транзакции");
    }
    const std::uint32_t txn_id = txn_.current_id();

    auto records = wal_->read_all();
    if (!records.ok()) {
        return records.status();
    }
    std::vector<std::uint32_t> touched;
    for (auto it = records.value().rbegin(); it != records.value().rend(); ++it) {
        if (it->type != WalRecordType::PageUpdate || it->txn_id != txn_id) {
            continue;
        }
        const Status restored = disk_->restore_page(it->page_id, it->before);
        if (!restored.ok()) {
            return restored;
        }
        touched.push_back(it->page_id);
    }
    for (const std::uint32_t page_id : touched) {
        (void)buffer_pool_->discard_page(page_id);
    }

    const Status repaired = disk_->repair_header();
    if (!repaired.ok()) {
        return repaired;
    }
    const Status cleared = wal_->reset();
    if (!cleared.ok()) {
        return cleared;
    }
    buffer_pool_->set_transaction(0);
    const Status rolled_back = txn_.rollback();
    (void)lock_manager_.unlock_all(txn_id);
    txn_owner_ = std::thread::id{};
    return rolled_back;
}

/// Сбросить страницы и очистить журнал.
Status Database::checkpoint() {
    std::lock_guard<std::recursive_mutex> guard(engine_mutex_);
    if (txn_.active()) {
        return Status::error(StatusCode::TransactionAlreadyActive,
                             "CHECKPOINT внутри транзакции не поддерживается");
    }
    if (catalog_dirty_) {
        const Status saved = save_catalog();
        if (!saved.ok()) {
            return saved;
        }
    }
    const Status flushed = flush_pages();
    if (!flushed.ok()) {
        return flushed;
    }
    if (wal_ != nullptr) {
        return wal_->reset();
    }
    return Status::success();
}

/// Сбросить всё на диск.
Status Database::flush() {
    std::lock_guard<std::recursive_mutex> guard(engine_mutex_);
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

/// Владеет ли текущий поток активной транзакцией.
bool Database::is_transaction_owner() const noexcept {
    return txn_.active() && txn_owner_ == std::this_thread::get_id();
}

/// Владелец блокировок текущей операции (0 — автозафиксация).
std::uint32_t Database::lock_holder() const noexcept {
    return is_transaction_owner() ? txn_.current_id() : 0u;
}

/// Имена таблиц, которые затрагивает инструкция.
std::vector<std::string> Database::statement_tables(const sql::Statement& statement) const {
    std::vector<std::string> tables;
    switch (statement.kind()) {
        case sql::StatementKind::CreateTable:
            tables.push_back(static_cast<const sql::CreateTableStmt&>(statement).table);
            break;
        case sql::StatementKind::DropTable:
            tables.push_back(static_cast<const sql::DropTableStmt&>(statement).table);
            break;
        case sql::StatementKind::CreateIndex:
            tables.push_back(static_cast<const sql::CreateIndexStmt&>(statement).table);
            break;
        case sql::StatementKind::DropIndex:
            // Имя индекса не даёт имени таблицы без обращения к каталогу;
            // DDL и так сериализуется engine-мьютексом, таблицу не блокируем.
            break;
        case sql::StatementKind::DescribeTable:
            tables.push_back(static_cast<const sql::DescribeStmt&>(statement).table);
            break;
        case sql::StatementKind::Insert:
            tables.push_back(static_cast<const sql::InsertStmt&>(statement).table);
            break;
        case sql::StatementKind::Select: {
            const auto& select = static_cast<const sql::SelectStmt&>(statement);
            if (select.has_from) {
                tables.push_back(select.from_table);
            }
            for (const sql::JoinClause& join : select.joins) {
                tables.push_back(join.table);
            }
            break;
        }
        case sql::StatementKind::Update:
            tables.push_back(static_cast<const sql::UpdateStmt&>(statement).table);
            break;
        case sql::StatementKind::Delete:
            tables.push_back(static_cast<const sql::DeleteStmt&>(statement).table);
            break;
        case sql::StatementKind::Explain: {
            const auto& explain = static_cast<const sql::ExplainStmt&>(statement);
            if (explain.statement != nullptr) {
                return statement_tables(*explain.statement);
            }
            break;
        }
        case sql::StatementKind::Begin:
        case sql::StatementKind::Commit:
        case sql::StatementKind::Rollback:
        case sql::StatementKind::Checkpoint:
            break;
    }
    return tables;
}

/// Нужна ли инструкции монопольная блокировка.
bool Database::statement_writes(sql::StatementKind kind) noexcept {
    switch (kind) {
        case sql::StatementKind::CreateTable:
        case sql::StatementKind::DropTable:
        case sql::StatementKind::CreateIndex:
        case sql::StatementKind::DropIndex:
        case sql::StatementKind::Insert:
        case sql::StatementKind::Update:
        case sql::StatementKind::Delete:
            return true;
        case sql::StatementKind::DescribeTable:
        case sql::StatementKind::Select:
        case sql::StatementKind::Explain:
        case sql::StatementKind::Begin:
        case sql::StatementKind::Commit:
        case sql::StatementKind::Rollback:
        case sql::StatementKind::Checkpoint:
            return false;
    }
    return false;
}

/// Стабильный id ресурса блокировки для таблицы.
std::uint32_t Database::lock_id_for(std::string_view table) {
    const std::string key = table_key(table);
    std::lock_guard<std::mutex> guard(lock_registry_mutex_);
    const auto found = table_lock_ids_.find(key);
    if (found != table_lock_ids_.end()) {
        return found->second;
    }
    const std::uint32_t id = next_lock_id_++;
    table_lock_ids_.emplace(key, id);
    return id;
}

/// Захватить блокировки таблиц инструкции (до выполнения).
Status Database::acquire_statement_locks(const sql::Statement& statement,
                                         std::uint32_t holder) {
    const sql::StatementKind kind = statement.kind();
    if (kind == sql::StatementKind::Begin || kind == sql::StatementKind::Commit ||
        kind == sql::StatementKind::Rollback || kind == sql::StatementKind::Checkpoint ||
        kind == sql::StatementKind::Explain) {
        return Status::success();
    }

    const bool write = statement_writes(kind);
    std::vector<std::uint32_t> ids;
    for (const std::string& name : statement_tables(statement)) {
        ids.push_back(lock_id_for(name));
    }
    std::sort(ids.begin(), ids.end());
    ids.erase(std::unique(ids.begin(), ids.end()), ids.end());

    std::vector<std::uint32_t> acquired;
    for (const std::uint32_t id : ids) {
        const std::optional<LockMode> held = lock_manager_.lock_mode(holder, id);
        if (held.has_value() && (!write || *held == LockMode::Exclusive)) {
            continue;
        }
        const Status status = write ? lock_manager_.lock_exclusive(holder, id)
                                    : lock_manager_.lock_shared(holder, id);
        if (!status.ok()) {
            for (const std::uint32_t rollback_id : acquired) {
                (void)lock_manager_.unlock(holder, rollback_id);
            }
            return status;
        }
        if (!held.has_value()) {
            acquired.push_back(id);
        }
    }
    return Status::success();
}

/// Снимок статистики менеджера блокировок.
LockStats Database::lock_stats() const {
    std::lock_guard<std::recursive_mutex> guard(engine_mutex_);
    return lock_manager_.stats();
}

/// Задать таймаут ожидания блокировки.
void Database::set_lock_timeout(std::chrono::milliseconds timeout) {
    lock_manager_.set_timeout(timeout);
}

/// Выполнить DDL.
Result<exec::DdlResult> Database::execute_ddl(const sql::Statement& statement) {
    if (is_transaction_owner() && statement.kind() != sql::StatementKind::DescribeTable) {
        return Status::error(StatusCode::NotImplemented,
                             "DDL внутри транзакции не поддерживается");
    }
    const std::uint32_t holder = lock_holder();
    const Status locked = acquire_statement_locks(statement, holder);
    if (!locked.ok()) {
        return locked;
    }
    AutoLockRelease release(lock_manager_, holder, !is_transaction_owner());
    std::lock_guard<std::recursive_mutex> guard(engine_mutex_);
    buffer_pool_->set_transaction(holder);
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

    const std::uint32_t holder = lock_holder();
    const Status locked = acquire_statement_locks(statement, holder);
    if (!locked.ok()) {
        return locked;
    }
    AutoLockRelease release(lock_manager_, holder, !is_transaction_owner());
    std::lock_guard<std::recursive_mutex> guard(engine_mutex_);
    buffer_pool_->set_transaction(holder);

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

    if (!is_transaction_owner()) {
        const Status flushed = flush_pages();
        if (!flushed.ok()) {
            return flushed;
        }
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

    const std::uint32_t holder = lock_holder();
    const Status locked = acquire_statement_locks(statement, holder);
    if (!locked.ok()) {
        return locked;
    }
    AutoLockRelease release(lock_manager_, holder, !is_transaction_owner());
    std::lock_guard<std::recursive_mutex> guard(engine_mutex_);
    buffer_pool_->set_transaction(holder);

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

    auto first_table = catalog_.find_table(statement.from_table);
    if (!first_table.ok()) {
        return first_table.status();
    }
    auto first_heap = table_heap(statement.from_table);
    if (!first_heap.ok()) {
        return first_heap.status();
    }

    std::vector<SourceInfo> sources;
    std::vector<exec::RowSource> row_sources;
    auto rebuild_sources = [&]() {
        row_sources.clear();
        row_sources.reserve(sources.size());
        for (const SourceInfo& source : sources) {
            row_sources.push_back(exec::RowSource{&source.table->schema, source.table->name,
                                                  source.alias, source.offset});
        }
    };

    SourceInfo first_source;
    first_source.table = first_table.value();
    first_source.heap = first_heap.value();
    first_source.alias = statement.from_alias;
    first_source.offset = 0;
    first_source.width = first_table.value()->schema.size();
    sources.push_back(first_source);
    rebuild_sources();

    std::size_t width = first_source.width;
    std::vector<Row> rows;
    std::uint32_t pages_read = 0;
    std::string scan_label = "SeqScan";
    bool used_hash = false;
    bool used_nested = false;

    if (statement.joins.empty()) {
        const std::optional<IndexPredicate> predicate =
            make_index_predicate(*first_table.value(), statement.where.get());
        if (predicate.has_value()) {
            const Column& key_column = first_table.value()->schema.at(predicate->column);
            BPlusTree tree(*buffer_pool_, predicate->index->root_page_id, key_column.type,
                           predicate->index->unique);
            auto rids = tree.range(predicate->has_low ? &predicate->low : nullptr,
                                   predicate->has_high ? &predicate->high : nullptr);
            if (!rids.ok()) {
                return rids.status();
            }
            rows.reserve(rids.value().size());
            for (const RID& rid : rids.value()) {
                auto bytes = first_heap.value()->get_tuple(rid);
                if (!bytes.ok()) {
                    if (bytes.status().code() == StatusCode::PageNotFound) {
                        continue;
                    }
                    return bytes.status();
                }
                auto decoded = decode_row(first_table.value()->schema, bytes.value());
                if (!decoded.ok()) {
                    return decoded.status();
                }
                rows.push_back(std::move(decoded).value());
            }
            pages_read = static_cast<std::uint32_t>(rows.size());
            scan_label = std::format("IndexScan {} using {}", first_table.value()->name,
                                     predicate->index->name);
        } else {
            auto loaded = load_rows(*first_table.value(), *first_heap.value(), pages_read);
            if (!loaded.ok()) {
                return loaded.status();
            }
            rows = std::move(loaded).value();
        }
    } else {
        auto loaded = load_rows(*first_table.value(), *first_heap.value(), pages_read);
        if (!loaded.ok()) {
            return loaded.status();
        }
        rows = std::move(loaded).value();

        for (const sql::JoinClause& join : statement.joins) {
            auto right_table = catalog_.find_table(join.table);
            if (!right_table.ok()) {
                return right_table.status();
            }
            auto right_heap = table_heap(join.table);
            if (!right_heap.ok()) {
                return right_heap.status();
            }
            std::uint32_t right_pages = 0;
            auto right_rows = load_rows(*right_table.value(), *right_heap.value(), right_pages);
            if (!right_rows.ok()) {
                return right_rows.status();
            }
            pages_read += right_pages;

            SourceInfo right_source;
            right_source.table = right_table.value();
            right_source.heap = right_heap.value();
            right_source.alias = join.alias;
            right_source.offset = width;
            right_source.width = right_table.value()->schema.size();

            std::vector<exec::RowSource> join_sources = row_sources;
            join_sources.push_back(exec::RowSource{&right_table.value()->schema,
                                                   right_table.value()->name, join.alias,
                                                   right_source.offset});
            RowContext join_context;
            join_context.sources = &join_sources;

            if (join.on == nullptr) {
                return Status::error(StatusCode::InvalidArgument, "JOIN требует условие ON");
            }
            const Status bound = Binder::bind_expression(*join.on, join_context);
            if (!bound.ok()) {
                return bound;
            }
            if (contains_aggregate(join.on.get())) {
                return Status::error(StatusCode::InvalidArgument,
                                     "агрегаты в ON не поддерживаются");
            }

            std::optional<std::size_t> left_key;
            std::optional<std::size_t> right_key;
            if (join.on->kind() == sql::ExprKind::Binary) {
                const auto& binary = static_cast<const sql::BinaryExpr&>(*join.on);
                if (binary.op == sql::BinaryExpr::Op::Eq &&
                    binary.left->kind() == sql::ExprKind::ColumnRef &&
                    binary.right->kind() == sql::ExprKind::ColumnRef) {
                    auto left_resolved = exec::resolve_column(
                        static_cast<const sql::ColumnRefExpr&>(*binary.left), join_context);
                    auto right_resolved = exec::resolve_column(
                        static_cast<const sql::ColumnRefExpr&>(*binary.right), join_context);
                    if (left_resolved.ok() && right_resolved.ok()) {
                        const std::size_t left_index = left_resolved.value().index;
                        const std::size_t right_index = right_resolved.value().index;
                        if (left_index < width && right_index >= right_source.offset) {
                            left_key = left_index;
                            right_key = right_index - right_source.offset;
                        } else if (right_index < width &&
                                   left_index >= right_source.offset) {
                            left_key = right_index;
                            right_key = left_index - right_source.offset;
                        }
                    }
                }
            }

            std::vector<Row> joined;
            if (left_key.has_value() && right_key.has_value()) {
                used_hash = true;
                std::unordered_map<std::string, std::vector<std::size_t>> buckets;
                for (std::size_t i = 0; i < right_rows.value().size(); ++i) {
                    const Value& value = right_rows.value()[i][*right_key];
                    if (value.is_null()) {
                        continue;
                    }
                    buckets[join_key(value)].push_back(i);
                }
                for (const Row& left : rows) {
                    bool matched = false;
                    const Value& value = left[*left_key];
                    if (!value.is_null()) {
                        const auto found = buckets.find(join_key(value));
                        if (found != buckets.end()) {
                            for (const std::size_t index : found->second) {
                                Row combined = left;
                                combined.insert(combined.end(),
                                                right_rows.value()[index].begin(),
                                                right_rows.value()[index].end());
                                joined.push_back(std::move(combined));
                                matched = true;
                            }
                        }
                    }
                    if (!matched && join.left) {
                        Row combined = left;
                        combined.resize(width + right_source.width, Value::null());
                        joined.push_back(std::move(combined));
                    }
                }
            } else {
                used_nested = true;
                for (const Row& left : rows) {
                    bool matched = false;
                    for (const Row& right : right_rows.value()) {
                        Row combined = left;
                        combined.insert(combined.end(), right.begin(), right.end());
                        auto truth = evaluate_truth(*join.on, combined, join_context);
                        if (!truth.ok()) {
                            return truth.status();
                        }
                        if (truth.value().has_value() && *truth.value()) {
                            joined.push_back(std::move(combined));
                            matched = true;
                        }
                    }
                    if (!matched && join.left) {
                        Row combined = left;
                        combined.resize(width + right_source.width, Value::null());
                        joined.push_back(std::move(combined));
                    }
                }
            }

            rows = std::move(joined);
            sources.push_back(right_source);
            width += right_source.width;
            rebuild_sources();
        }

        if (used_hash && used_nested) {
            scan_label = "Join (Hash + NestedLoop)";
        } else if (used_hash) {
            scan_label = "HashJoin";
        } else {
            scan_label = "NestedLoopJoin";
        }
    }

    RowContext context;
    context.sources = &row_sources;

    const Status where_bound = Binder::bind_where(statement.where.get(), context);
    if (!where_bound.ok()) {
        return where_bound;
    }
    if (contains_aggregate(statement.where.get())) {
        return Status::error(StatusCode::InvalidArgument,
                             "агрегаты в WHERE не поддерживаются");
    }

    for (const sql::SelectItem& item : statement.items) {
        if (!item.star && item.expr != nullptr) {
            const Status bound = Binder::bind_expression(*item.expr, context);
            if (!bound.ok()) {
                return bound;
            }
        }
    }
    for (const sql::ExprPtr& group : statement.group_by) {
        const Status bound = Binder::bind_expression(*group, context);
        if (!bound.ok()) {
            return bound;
        }
        if (contains_aggregate(group.get())) {
            return Status::error(StatusCode::InvalidArgument,
                                 "агрегаты в GROUP BY не поддерживаются");
        }
    }
    if (statement.having != nullptr) {
        const Status bound = Binder::bind_expression(*statement.having, context);
        if (!bound.ok()) {
            return bound;
        }
    }

    std::vector<Row> filtered;
    filtered.reserve(rows.size());
    for (const Row& row : rows) {
        auto matched = matches_where(statement.where.get(), row, context);
        if (!matched.ok()) {
            return matched.status();
        }
        if (matched.value()) {
            filtered.push_back(row);
        }
    }

    std::vector<const sql::FunctionCallExpr*> aggregate_calls;
    for (const sql::SelectItem& item : statement.items) {
        Status status = collect_aggregate_calls(item.expr.get(), aggregate_calls);
        if (!status.ok()) {
            return status;
        }
    }
    Status having_calls = collect_aggregate_calls(statement.having.get(), aggregate_calls);
    if (!having_calls.ok()) {
        return having_calls;
    }
    for (const sql::OrderByItem& item : statement.order_by) {
        Status status = collect_aggregate_calls(item.expr.get(), aggregate_calls);
        if (!status.ok()) {
            return status;
        }
    }

    const bool grouping = !statement.group_by.empty() || !aggregate_calls.empty() ||
                          statement.having != nullptr;

    std::unordered_map<std::string, const sql::Expr*> aliases;
    for (const sql::SelectItem& item : statement.items) {
        if (!item.alias.empty() && item.expr != nullptr) {
            aliases[to_lower_ascii(item.alias)] = item.expr.get();
        }
    }

    std::vector<ProjectedRow> projected;
    std::vector<std::string> headers;

    if (grouping) {
        for (const sql::SelectItem& item : statement.items) {
            if (item.star || item.expr == nullptr) {
                return Status::error(StatusCode::InvalidArgument,
                                     "SELECT * несовместим с GROUP BY/агрегатами");
            }
            headers.push_back(select_header(item));
        }

        std::unordered_set<std::string> group_keys;
        for (const sql::ExprPtr& group : statement.group_by) {
            collect_column_keys(group.get(), group_keys);
        }
        for (const sql::SelectItem& item : statement.items) {
            Status status = validate_group_expression(item.expr.get(), group_keys);
            if (!status.ok()) {
                return status;
            }
        }
        Status having_status = validate_group_expression(statement.having.get(), group_keys);
        if (!having_status.ok()) {
            return having_status;
        }

        struct GroupBucket {
            Row representative;
            std::vector<Row> rows;
        };
        std::vector<GroupBucket> groups;
        if (statement.group_by.empty()) {
            GroupBucket bucket;
            if (!filtered.empty()) {
                bucket.representative = filtered.front();
            }
            bucket.rows = filtered;
            groups.push_back(std::move(bucket));
        } else {
            std::unordered_map<std::string, std::size_t> group_index;
            for (const Row& row : filtered) {
                Row key_values;
                key_values.reserve(statement.group_by.size());
                for (const sql::ExprPtr& group : statement.group_by) {
                    auto value = evaluate_expression(*group, row, context);
                    if (!value.ok()) {
                        return value.status();
                    }
                    key_values.push_back(std::move(value).value());
                }
                const std::string key = row_key(key_values);
                const auto found = group_index.find(key);
                if (found == group_index.end()) {
                    group_index.emplace(key, groups.size());
                    GroupBucket bucket;
                    bucket.representative = row;
                    bucket.rows.push_back(row);
                    groups.push_back(std::move(bucket));
                } else {
                    groups[found->second].rows.push_back(row);
                }
            }
        }

        std::unordered_set<std::string> seen;
        for (const GroupBucket& group : groups) {
            exec::AggregateValues aggregate_values;
            for (const sql::FunctionCallExpr* call : aggregate_calls) {
                auto value = compute_aggregate(*call, group.rows, context);
                if (!value.ok()) {
                    return value.status();
                }
                aggregate_values.emplace(call, std::move(value).value());
            }

            if (statement.having != nullptr) {
                auto truth = evaluate_truth(*statement.having, group.representative, context,
                                            &aggregate_values);
                if (!truth.ok()) {
                    return truth.status();
                }
                if (!truth.value().has_value() || !*truth.value()) {
                    continue;
                }
            }

            Row output;
            output.reserve(statement.items.size());
            for (const sql::SelectItem& item : statement.items) {
                auto value = evaluate_expression(*item.expr, group.representative, context,
                                                 &aggregate_values);
                if (!value.ok()) {
                    return value.status();
                }
                output.push_back(std::move(value).value());
            }

            if (statement.distinct) {
                if (!seen.insert(row_key(output)).second) {
                    continue;
                }
            }

            std::vector<Value> keys;
            keys.reserve(statement.order_by.size());
            for (const sql::OrderByItem& item : statement.order_by) {
                const sql::Expr* expression = item.expr.get();
                if (item.expr->kind() == sql::ExprKind::ColumnRef) {
                    const auto& reference =
                        static_cast<const sql::ColumnRefExpr&>(*item.expr);
                    if (reference.table.empty()) {
                        const auto found = aliases.find(to_lower_ascii(reference.name));
                        if (found != aliases.end()) {
                            expression = found->second;
                        }
                    }
                }
                auto value = evaluate_expression(*expression, group.representative, context,
                                                 &aggregate_values);
                if (!value.ok()) {
                    return value.status();
                }
                keys.push_back(std::move(value).value());
            }
            projected.push_back(ProjectedRow{std::move(output), std::move(keys)});
        }
    } else {
        std::vector<OutputColumn> columns;
        if (statement.items.size() == 1 && statement.items.front().star) {
            columns.reserve(width);
            for (std::size_t i = 0; i < width; ++i) {
                std::string header;
                for (const SourceInfo& source : sources) {
                    if (i >= source.offset && i < source.offset + source.width) {
                        header = source.table->schema.at(i - source.offset).name;
                        break;
                    }
                }
                columns.push_back(OutputColumn{nullptr, i, std::move(header)});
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
                columns.push_back(
                    OutputColumn{item.expr.get(), std::nullopt, select_header(item)});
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
            sort_keys.push_back(SortKey{expression, item.descending});
        }

        std::unordered_set<std::string> seen;
        for (const Row& row : filtered) {
            Row output;
            output.reserve(columns.size());
            for (const OutputColumn& column : columns) {
                if (column.column.has_value()) {
                    output.push_back(row[*column.column]);
                } else {
                    auto value = evaluate_expression(*column.expression, row, context);
                    if (!value.ok()) {
                        return value.status();
                    }
                    output.push_back(std::move(value).value());
                }
            }
            if (statement.distinct) {
                if (!seen.insert(row_key(output)).second) {
                    continue;
                }
            }
            std::vector<Value> keys;
            keys.reserve(sort_keys.size());
            for (const SortKey& sort_key : sort_keys) {
                auto value = evaluate_expression(*sort_key.expression, row, context);
                if (!value.ok()) {
                    return value.status();
                }
                keys.push_back(std::move(value).value());
            }
            projected.push_back(ProjectedRow{std::move(output), std::move(keys)});
        }

        headers.reserve(columns.size());
        for (const OutputColumn& column : columns) {
            headers.push_back(column.header);
        }
    }

    if (!statement.order_by.empty()) {
        std::stable_sort(projected.begin(), projected.end(),
                         [&](const ProjectedRow& left, const ProjectedRow& right) {
                             for (std::size_t i = 0; i < statement.order_by.size(); ++i) {
                                 const int cmp =
                                     compare_sort_values(left.sort_keys[i], right.sort_keys[i]);
                                 if (cmp != 0) {
                                     return statement.order_by[i].descending ? cmp > 0 : cmp < 0;
                                 }
                             }
                             return false;
                         });
    }

    apply_limit_offset(projected, statement.has_limit, statement.limit, statement.has_offset,
                       statement.offset);

    exec::SelectResult result;
    result.headers = std::move(headers);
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

    const std::uint32_t holder = lock_holder();
    const Status locked = acquire_statement_locks(statement, holder);
    if (!locked.ok()) {
        return locked;
    }
    AutoLockRelease release(lock_manager_, holder, !is_transaction_owner());
    std::lock_guard<std::recursive_mutex> guard(engine_mutex_);
    buffer_pool_->set_transaction(holder);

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
    if (!is_transaction_owner()) {
        const Status flushed = flush_pages();
        if (!flushed.ok()) {
            return flushed;
        }
    }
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

    const std::uint32_t holder = lock_holder();
    const Status locked = acquire_statement_locks(statement, holder);
    if (!locked.ok()) {
        return locked;
    }
    AutoLockRelease release(lock_manager_, holder, !is_transaction_owner());
    std::lock_guard<std::recursive_mutex> guard(engine_mutex_);
    buffer_pool_->set_transaction(holder);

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
    if (!is_transaction_owner()) {
        const Status flushed = flush_pages();
        if (!flushed.ok()) {
            return flushed;
        }
    }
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
    std::lock_guard<std::recursive_mutex> guard(engine_mutex_);
    switch (statement.kind()) {
        case sql::StatementKind::Select: {
            const auto& select = static_cast<const sql::SelectStmt&>(statement);
            if (!select.has_from) {
                return std::string{"Project (без FROM)\n"};
            }

            auto first_table = catalog_.find_table(select.from_table);
            if (!first_table.ok()) {
                return first_table.status();
            }

            std::vector<exec::RowSource> row_sources;
            row_sources.push_back(exec::RowSource{&first_table.value()->schema,
                                                  first_table.value()->name,
                                                  select.from_alias, 0});
            std::size_t width = first_table.value()->schema.size();
            for (const sql::JoinClause& join : select.joins) {
                auto joined = catalog_.find_table(join.table);
                if (!joined.ok()) {
                    return joined.status();
                }
                row_sources.push_back(exec::RowSource{&joined.value()->schema,
                                                      joined.value()->name, join.alias, width});
                width += joined.value()->schema.size();
                RowContext join_context;
                join_context.sources = &row_sources;
                if (join.on == nullptr) {
                    return Status::error(StatusCode::InvalidArgument,
                                         "JOIN требует условие ON");
                }
                const Status join_bound = Binder::bind_expression(*join.on, join_context);
                if (!join_bound.ok()) {
                    return join_bound;
                }
            }

            RowContext context;
            context.sources = &row_sources;
            const Status bound = Binder::bind_where(select.where.get(), context);
            if (!bound.ok()) {
                return bound;
            }
            for (const sql::SelectItem& item : select.items) {
                if (!item.star && item.expr != nullptr) {
                    const Status item_bound = Binder::bind_expression(*item.expr, context);
                    if (!item_bound.ok()) {
                        return item_bound;
                    }
                }
            }
            for (const sql::ExprPtr& group : select.group_by) {
                const Status group_bound = Binder::bind_expression(*group, context);
                if (!group_bound.ok()) {
                    return group_bound;
                }
            }
            if (select.having != nullptr) {
                const Status having_bound = Binder::bind_expression(*select.having, context);
                if (!having_bound.ok()) {
                    return having_bound;
                }
            }
            std::unordered_set<std::string> aliases;
            for (const sql::SelectItem& item : select.items) {
                if (!item.alias.empty()) {
                    aliases.insert(to_lower_ascii(item.alias));
                }
            }
            for (const sql::OrderByItem& item : select.order_by) {
                bool is_alias = false;
                if (item.expr->kind() == sql::ExprKind::ColumnRef) {
                    const auto& reference = static_cast<const sql::ColumnRefExpr&>(*item.expr);
                    is_alias = reference.table.empty() &&
                               aliases.find(to_lower_ascii(reference.name)) != aliases.end();
                }
                if (is_alias) {
                    continue;
                }
                const Status order_bound = Binder::bind_expression(*item.expr, context);
                if (!order_bound.ok()) {
                    return order_bound;
                }
            }

            std::vector<const sql::FunctionCallExpr*> aggregate_calls;
            for (const sql::SelectItem& item : select.items) {
                Status status = collect_aggregate_calls(item.expr.get(), aggregate_calls);
                if (!status.ok()) {
                    return status;
                }
            }
            Status having_calls =
                collect_aggregate_calls(select.having.get(), aggregate_calls);
            if (!having_calls.ok()) {
                return having_calls;
            }
            const bool grouping = !select.group_by.empty() || !aggregate_calls.empty() ||
                                  select.having != nullptr;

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

            if (!select.group_by.empty()) {
                std::string group = "GroupBy [";
                for (std::size_t i = 0; i < select.group_by.size(); ++i) {
                    if (i > 0) {
                        group += ", ";
                    }
                    group += format_expression(*select.group_by[i]);
                }
                group += ']';
                plan += plan_line(level++, group);
            }
            if (select.having != nullptr) {
                plan += plan_line(level++, "Having (" + format_expression(*select.having) + ")");
            }

            if (grouping && select.group_by.empty()) {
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

            if (select.joins.empty()) {
                const std::optional<IndexPredicate> predicate =
                    make_index_predicate(*first_table.value(), select.where.get());
                if (predicate.has_value()) {
                    plan += plan_line(level, std::format("IndexScan {} using {}",
                                                         first_table.value()->name,
                                                         predicate->index->name));
                } else {
                    plan += plan_line(level, "SeqScan " + first_table.value()->name);
                }
                return plan;
            }

            for (const sql::JoinClause& join : select.joins) {
                const std::string kind = join.left ? "LeftJoin" : "Join";
                const std::string condition =
                    join.on != nullptr ? format_expression(*join.on) : "?";
                plan += plan_line(level++, std::format("{} {} ON ({})", kind, join.table,
                                                       condition));
            }
            plan += plan_line(level, "SeqScan " + first_table.value()->name);
            for (const sql::JoinClause& join : select.joins) {
                plan += plan_line(level, "SeqScan " + join.table);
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
        case sql::StatementKind::Begin:
            return std::string{"Transaction BEGIN\n"};
        case sql::StatementKind::Commit:
            return std::string{"Transaction COMMIT\n"};
        case sql::StatementKind::Rollback:
            return std::string{"Transaction ROLLBACK\n"};
        case sql::StatementKind::Checkpoint:
            return std::string{"CHECKPOINT\n"};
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
    std::lock_guard<std::recursive_mutex> guard(engine_mutex_);
    const TableHeap* heap = find_heap(table);
    if (heap == nullptr) {
        return Status::error(StatusCode::TableNotFound,
                             std::format("таблица \"{}\" не найдена", table));
    }
    return heap->count_rows();
}

/// Статистика БД и последнего запроса.
exec::DatabaseStats Database::stats() const {
    std::lock_guard<std::recursive_mutex> guard(engine_mutex_);
    exec::DatabaseStats result;
    result.page_count = disk_->page_count();
    result.pool_size = buffer_pool_->pool_size();
    result.pages_in_cache = buffer_pool_->pages_in_cache();
    result.dirty_pages = buffer_pool_->dirty_pages();
    result.hits = buffer_pool_->hits();
    result.misses = buffer_pool_->misses();
    const LockStats locks = lock_manager_.stats();
    result.lock_granted = locks.granted;
    result.lock_waits = locks.waits;
    result.lock_timeouts = locks.timeouts;
    result.lock_deadlocks = locks.deadlocks;
    result.last_query_seconds = last_query_seconds_;
    result.last_pages_read = last_pages_read_;
    result.last_rows = last_rows_;
    result.last_plan = last_plan_;
    return result;
}

}  // namespace minidb
