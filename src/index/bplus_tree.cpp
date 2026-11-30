// MiniDB — реализация B+Tree-индекса
//
//  Узлы лежат в страницах типа Index. Лист хранит пары «ключ + RID» и
//  ссылку на следующий лист; внутренний узел — разделители и ссылки на
//  детей. Вставка при переполнении делит узел и поднимает разделитель,
//  удаление убирает пару и пустые листья, корень схлопывается при
//  необходимости. Ключи кодируются с тегом типа, поэтому в одном дереве
//  сравниваются значения одной колонки.

#include "minidb/index/bplus_tree.hpp"

#include "minidb/common/byte_io.hpp"

#include <algorithm>
#include <bit>
#include <format>
#include <iterator>
#include <span>
#include <unordered_set>
#include <utility>

namespace minidb {
namespace {

/// Смещения полей в узле индекса (после общего заголовка страницы).
constexpr std::size_t kNodeLeafOffset = kPageHeaderSize;
constexpr std::size_t kNodeTypeOffset = kPageHeaderSize + 1;
constexpr std::size_t kNodeCountOffset = kPageHeaderSize + 2;
constexpr std::size_t kNodeLinkOffset = kPageHeaderSize + 4;
constexpr std::size_t kNodeDataOffset = kPageHeaderSize + 8;

/// Максимальная глубина спуска (защита от зацикливания).
constexpr std::size_t kMaxDepth = 64;

/// Одна запись узла: ключ и либо RID (лист), либо ссылка на ребёнка.
struct NodeEntry {
    Value key;
    RID rid;
    std::uint32_t child = kInvalidPageId;
};

/// Узел B+Tree в памяти.
struct Node {
    std::uint32_t page_id = kInvalidPageId;
    bool leaf = true;
    TypeId key_type = TypeId::Invalid;
    std::uint32_t link = kInvalidPageId;  ///< следующий лист или левый ребёнок
    std::vector<NodeEntry> entries;
};

/// Результат вставки: произошёл ли split и что поднять наверх.
struct SplitResult {
    bool split = false;
    Value key;
    std::uint32_t right_page = kInvalidPageId;
};

/// Сравнить ключи в порядке B+Tree.
int compare_keys(const Value& left, const Value& right) {
    const auto ordering = left.total_order(right);
    if (ordering < 0) {
        return -1;
    }
    if (ordering > 0) {
        return 1;
    }
    return 0;
}

/// Размер закодированного ключа с тегом типа.
std::size_t key_size(const Value& value) {
    if (value.is_null()) {
        return 1;
    }
    switch (value.type()) {
        case TypeId::Int: return 5;
        case TypeId::BigInt: return 9;
        case TypeId::Double: return 9;
        case TypeId::Bool: return 2;
        case TypeId::Varchar: return 5 + value.as_varchar().size();
        default: return 1;
    }
}

/// Записать закодированный ключ прямо в буфер страницы.
void write_key(std::uint8_t* dest, const Value& value) {
    if (value.is_null()) {
        dest[0] = 0;
        return;
    }
    switch (value.type()) {
        case TypeId::Int:
            dest[0] = 1;
            store_u32(dest + 1, std::bit_cast<std::uint32_t>(value.as_int()));
            return;
        case TypeId::BigInt:
            dest[0] = 2;
            store_u64(dest + 1, std::bit_cast<std::uint64_t>(value.as_bigint()));
            return;
        case TypeId::Double:
            dest[0] = 3;
            store_u64(dest + 1, std::bit_cast<std::uint64_t>(value.as_double()));
            return;
        case TypeId::Bool:
            dest[0] = 4;
            dest[1] = value.as_bool() ? 1 : 0;
            return;
        case TypeId::Varchar: {
            dest[0] = 5;
            const std::string& text = value.as_varchar();
            store_u32(dest + 1, static_cast<std::uint32_t>(text.size()));
            std::copy(text.begin(), text.end(), dest + 5);
            return;
        }
        default:
            dest[0] = 0;
            return;
    }
}

/// Раскодировать значение ключа.
Result<Value> decode_key(std::span<const std::uint8_t> data) {
    ByteReader reader(data);
    std::uint8_t tag = 0;
    if (!reader.u8(tag)) {
        return Status::error(StatusCode::FileCorrupted, "ключ индекса пуст");
    }
    switch (tag) {
        case 0:
            return Value::null();
        case 1: {
            std::uint32_t raw = 0;
            if (!reader.u32(raw)) {
                return Status::error(StatusCode::FileCorrupted, "обрыв ключа INT");
            }
            return Value::make_int(std::bit_cast<std::int32_t>(raw));
        }
        case 2: {
            std::uint64_t raw = 0;
            if (!reader.u64(raw)) {
                return Status::error(StatusCode::FileCorrupted, "обрыв ключа BIGINT");
            }
            return Value::make_bigint(std::bit_cast<std::int64_t>(raw));
        }
        case 3: {
            std::uint64_t raw = 0;
            if (!reader.u64(raw)) {
                return Status::error(StatusCode::FileCorrupted, "обрыв ключа DOUBLE");
            }
            return Value::make_double(std::bit_cast<double>(raw));
        }
        case 4: {
            std::uint8_t raw = 0;
            if (!reader.u8(raw)) {
                return Status::error(StatusCode::FileCorrupted, "обрыв ключа BOOL");
            }
            return Value::make_bool(raw != 0);
        }
        case 5: {
            std::string text;
            if (!reader.string32(text)) {
                return Status::error(StatusCode::FileCorrupted, "обрыв ключа VARCHAR");
            }
            return Value::make_varchar(std::move(text));
        }
        default:
            return Status::error(StatusCode::FileCorrupted,
                                 std::format("неизвестный тег ключа {}", tag));
    }
}

/// Помещается ли узел в страницу.
bool node_fits(const Node& node) {
    std::size_t used = kNodeDataOffset;
    for (const NodeEntry& entry : node.entries) {
        used += 2 + key_size(entry.key) + (node.leaf ? 6 : 4);
        if (used > kPageSize) {
            return false;
        }
    }
    return used <= kPageSize;
}

/// Заполнить страницу содержимым узла.
void fill_page(Page& page, const Node& node) {
    page.zero();
    page.set_page_id(node.page_id);
    page.set_type(PageType::Index);
    page.set_next_page_id(kInvalidPageId);

    std::uint8_t* data = page.data();
    data[kNodeLeafOffset] = node.leaf ? 1 : 0;
    data[kNodeTypeOffset] = static_cast<std::uint8_t>(node.key_type);
    store_u16(data + kNodeCountOffset, static_cast<std::uint16_t>(node.entries.size()));
    store_u32(data + kNodeLinkOffset, node.link);

    std::size_t cursor = kNodeDataOffset;
    for (const NodeEntry& entry : node.entries) {
        const std::size_t size = key_size(entry.key);
        store_u16(data + cursor, static_cast<std::uint16_t>(size));
        cursor += 2;
        write_key(data + cursor, entry.key);
        cursor += size;
        if (node.leaf) {
            store_u32(data + cursor, entry.rid.page_id);
            cursor += 4;
            store_u16(data + cursor, entry.rid.slot);
            cursor += 2;
        } else {
            store_u32(data + cursor, entry.child);
            cursor += 4;
        }
    }
}

/// Прочитать узел из страницы.
Result<Node> load_node(BufferPoolManager& pool, std::uint32_t page_id) {
    auto page = pool.fetch_page(page_id);
    if (!page.ok()) {
        return page.status();
    }
    if (page.value()->type() != PageType::Index) {
        (void)pool.unpin_page(page_id, false);
        return Status::error(StatusCode::FileCorrupted,
                             std::format("страница {} не является узлом индекса", page_id));
    }

    const std::uint8_t* data = page.value()->data();
    Node node;
    node.page_id = page_id;
    node.leaf = data[kNodeLeafOffset] != 0;
    node.key_type = static_cast<TypeId>(data[kNodeTypeOffset]);
    const std::uint16_t count = load_u16(data + kNodeCountOffset);
    node.link = load_u32(data + kNodeLinkOffset);

    ByteReader reader(std::span<const std::uint8_t>(data + kNodeDataOffset,
                                                    kPageSize - kNodeDataOffset));
    node.entries.reserve(count);
    for (std::uint16_t i = 0; i < count; ++i) {
        std::uint16_t key_length = 0;
        if (!reader.u16(key_length)) {
            (void)pool.unpin_page(page_id, false);
            return Status::error(StatusCode::FileCorrupted, "обрыв длины ключа индекса");
        }
        std::span<const std::uint8_t> raw;
        if (!reader.bytes(key_length, raw)) {
            (void)pool.unpin_page(page_id, false);
            return Status::error(StatusCode::FileCorrupted, "обрыв ключа индекса");
        }
        auto key = decode_key(raw);
        if (!key.ok()) {
            (void)pool.unpin_page(page_id, false);
            return key.status();
        }

        NodeEntry entry;
        entry.key = std::move(key).value();
        if (node.leaf) {
            std::uint32_t rid_page = 0;
            std::uint16_t rid_slot = 0;
            if (!reader.u32(rid_page) || !reader.u16(rid_slot)) {
                (void)pool.unpin_page(page_id, false);
                return Status::error(StatusCode::FileCorrupted, "обрыв RID в индексе");
            }
            entry.rid = RID{rid_page, rid_slot};
        } else {
            std::uint32_t child = 0;
            if (!reader.u32(child)) {
                (void)pool.unpin_page(page_id, false);
                return Status::error(StatusCode::FileCorrupted, "обрыв ссылки на ребёнка");
            }
            entry.child = child;
        }
        node.entries.push_back(std::move(entry));
    }

    (void)pool.unpin_page(page_id, false);
    return node;
}

/// Записать узел обратно в его страницу.
Status store_node(BufferPoolManager& pool, Node& node) {
    auto page = pool.fetch_page(node.page_id);
    if (!page.ok()) {
        return page.status();
    }
    fill_page(*page.value(), node);
    return pool.unpin_page(node.page_id, true);
}

/// Выделить новую страницу под узел.
Result<std::uint32_t> allocate_node(BufferPoolManager& pool, Node& node) {
    std::uint32_t page_id = kInvalidPageId;
    auto page = pool.new_page(page_id);
    if (!page.ok()) {
        return page.status();
    }
    node.page_id = page_id;
    fill_page(*page.value(), node);
    const Status unpinned = pool.unpin_page(page_id, true);
    if (!unpinned.ok()) {
        return unpinned;
    }
    return page_id;
}

/// Индекс ребёнка, в которого уходит ключ.
std::size_t child_index(const Node& node, const Value& key) {
    std::size_t low = 0;
    std::size_t high = node.entries.size();
    while (low < high) {
        const std::size_t mid = low + (high - low) / 2;
        if (compare_keys(node.entries[mid].key, key) <= 0) {
            low = mid + 1;
        } else {
            high = mid;
        }
    }
    return low;
}

/// Страница ребёнка по индексу.
std::uint32_t child_page(const Node& node, std::size_t index) {
    return index == 0 ? node.link : node.entries[index - 1].child;
}

/// Рекурсивная вставка.
Result<SplitResult> insert_recursive(BufferPoolManager& pool, std::uint32_t page_id,
                                     const Value& key, RID rid, bool unique) {
    auto loaded = load_node(pool, page_id);
    if (!loaded.ok()) {
        return loaded.status();
    }
    Node node = std::move(loaded).value();

    if (node.leaf) {
        const auto lower = std::lower_bound(
            node.entries.begin(), node.entries.end(), key,
            [](const NodeEntry& entry, const Value& other) {
                return compare_keys(entry.key, other) < 0;
            });
        if (unique && lower != node.entries.end() &&
            compare_keys(lower->key, key) == 0) {
            return Status::error(StatusCode::UniqueConstraintViolation,
                                 "нарушение уникальности индекса: ключ уже существует");
        }
        const auto upper = std::upper_bound(
            lower, node.entries.end(), key,
            [](const Value& other, const NodeEntry& entry) {
                return compare_keys(other, entry.key) < 0;
            });
        const std::size_t position =
            static_cast<std::size_t>(std::distance(node.entries.begin(), upper));

        NodeEntry entry;
        entry.key = key;
        entry.rid = rid;
        node.entries.insert(node.entries.begin() + static_cast<std::ptrdiff_t>(position),
                            std::move(entry));

        if (node_fits(node)) {
            const Status stored = store_node(pool, node);
            if (!stored.ok()) {
                return stored;
            }
            return SplitResult{};
        }

        if (node.entries.size() < 2) {
            return Status::error(StatusCode::PageFull, "ключ индекса не помещается в страницу");
        }
        const std::size_t middle = node.entries.size() / 2;
        Node right;
        right.leaf = true;
        right.key_type = node.key_type;
        right.link = node.link;
        right.entries.assign(std::make_move_iterator(node.entries.begin() +
                                                     static_cast<std::ptrdiff_t>(middle)),
                             std::make_move_iterator(node.entries.end()));
        node.entries.resize(middle);

        auto right_page = allocate_node(pool, right);
        if (!right_page.ok()) {
            return right_page.status();
        }
        node.link = right_page.value();
        const Status stored = store_node(pool, node);
        if (!stored.ok()) {
            return stored;
        }

        SplitResult split;
        split.split = true;
        split.key = right.entries.front().key;
        split.right_page = right_page.value();
        return split;
    }

    const std::size_t index = child_index(node, key);
    const std::uint32_t child = child_page(node, index);
    auto inserted = insert_recursive(pool, child, key, rid, unique);
    if (!inserted.ok()) {
        return inserted.status();
    }
    if (!inserted.value().split) {
        return SplitResult{};
    }

    NodeEntry separator;
    separator.key = std::move(inserted.value().key);
    separator.child = inserted.value().right_page;
    node.entries.insert(node.entries.begin() + static_cast<std::ptrdiff_t>(index),
                        std::move(separator));

    if (node_fits(node)) {
        const Status stored = store_node(pool, node);
        if (!stored.ok()) {
            return stored;
        }
        return SplitResult{};
    }

    const std::size_t middle = node.entries.size() / 2;
    Node right;
    right.leaf = false;
    right.key_type = node.key_type;
    right.link = node.entries[middle].child;
    right.entries.assign(std::make_move_iterator(node.entries.begin() +
                                                 static_cast<std::ptrdiff_t>(middle + 1)),
                         std::make_move_iterator(node.entries.end()));
    Value promoted = node.entries[middle].key;
    node.entries.resize(middle);

    auto right_page = allocate_node(pool, right);
    if (!right_page.ok()) {
        return right_page.status();
    }
    const Status stored = store_node(pool, node);
    if (!stored.ok()) {
        return stored;
    }

    SplitResult split;
    split.split = true;
    split.key = std::move(promoted);
    split.right_page = right_page.value();
    return split;
}

/// Рекурсивное удаление; возвращает true, если лист опустел.
Result<bool> remove_recursive(BufferPoolManager& pool, std::uint32_t page_id,
                              const Value& key, RID rid, bool is_root) {
    auto loaded = load_node(pool, page_id);
    if (!loaded.ok()) {
        return loaded.status();
    }
    Node node = std::move(loaded).value();

    if (node.leaf) {
        const auto found = std::find_if(
            node.entries.begin(), node.entries.end(), [&](const NodeEntry& entry) {
                return compare_keys(entry.key, key) == 0 && entry.rid.page_id == rid.page_id &&
                       entry.rid.slot == rid.slot;
            });
        if (found == node.entries.end()) {
            return false;
        }
        node.entries.erase(found);
        const Status stored = store_node(pool, node);
        if (!stored.ok()) {
            return stored;
        }
        return !is_root && node.entries.empty();
    }

    const std::size_t index = child_index(node, key);
    const std::uint32_t child = child_page(node, index);
    auto removed = remove_recursive(pool, child, key, rid, false);
    if (!removed.ok()) {
        return removed.status();
    }
    if (!removed.value()) {
        return false;
    }

    if (index == 0) {
        if (node.entries.empty()) {
            node.link = kInvalidPageId;
            const Status stored = store_node(pool, node);
            if (!stored.ok()) {
                return stored;
            }
            return true;
        }
        node.link = node.entries.front().child;
        node.entries.erase(node.entries.begin());
    } else {
        node.entries.erase(node.entries.begin() + static_cast<std::ptrdiff_t>(index - 1));
    }
    const Status stored = store_node(pool, node);
    if (!stored.ok()) {
        return stored;
    }
    return false;
}

}  // namespace

/// Привязать индекс к корню.
BPlusTree::BPlusTree(BufferPoolManager& buffer_pool, std::uint32_t root_page_id,
                     TypeId key_type, bool unique)
    : buffer_pool_(buffer_pool), root_page_id_(root_page_id), key_type_(key_type),
      unique_(unique) {}

/// Создать пустой индекс.
Result<std::uint32_t> BPlusTree::create(BufferPoolManager& buffer_pool, TypeId key_type) {
    Node root;
    root.leaf = true;
    root.key_type = key_type;
    root.link = kInvalidPageId;
    return allocate_node(buffer_pool, root);
}

/// Найти RID по ключу.
Result<std::optional<RID>> BPlusTree::find(const Value& key) {
    if (root_page_id_ == kInvalidPageId) {
        return Status::error(StatusCode::Internal, "индекс без корневой страницы");
    }
    std::uint32_t current = root_page_id_;
    for (std::size_t depth = 0; depth < kMaxDepth; ++depth) {
        auto loaded = load_node(buffer_pool_, current);
        if (!loaded.ok()) {
            return loaded.status();
        }
        const Node& node = loaded.value();
        if (node.leaf) {
            for (const NodeEntry& entry : node.entries) {
                if (compare_keys(entry.key, key) == 0) {
                    return std::optional<RID>{entry.rid};
                }
            }
            return std::optional<RID>{};
        }
        current = child_page(node, child_index(node, key));
    }
    return Status::error(StatusCode::FileCorrupted, "B+Tree глубже допустимого");
}

/// Собрать RID в диапазоне.
Result<std::vector<RID>> BPlusTree::range(const Value* low, const Value* high) {
    if (root_page_id_ == kInvalidPageId) {
        return Status::error(StatusCode::Internal, "индекс без корневой страницы");
    }

    std::uint32_t current = root_page_id_;
    for (std::size_t depth = 0; depth < kMaxDepth; ++depth) {
        auto loaded = load_node(buffer_pool_, current);
        if (!loaded.ok()) {
            return loaded.status();
        }
        const Node& node = loaded.value();
        if (node.leaf) {
            break;
        }
        current = low == nullptr ? node.link : child_page(node, child_index(node, *low));
        if (depth + 1 == kMaxDepth) {
            return Status::error(StatusCode::FileCorrupted, "B+Tree глубже допустимого");
        }
    }

    std::vector<RID> result;
    std::uint64_t visited = 0;
    while (current != kInvalidPageId) {
        if (++visited > 1'000'000u) {
            return Status::error(StatusCode::FileCorrupted, "цепочка листьев зациклена");
        }
        auto loaded = load_node(buffer_pool_, current);
        if (!loaded.ok()) {
            return loaded.status();
        }
        const Node& node = loaded.value();
        if (!node.leaf) {
            return Status::error(StatusCode::FileCorrupted, "ожидался лист индекса");
        }
        for (const NodeEntry& entry : node.entries) {
            if (low != nullptr && compare_keys(entry.key, *low) < 0) {
                continue;
            }
            if (high != nullptr && compare_keys(entry.key, *high) > 0) {
                return result;
            }
            result.push_back(entry.rid);
        }
        current = node.link;
    }
    return result;
}

/// Вставить ключ и RID.
Status BPlusTree::insert(const Value& key, RID rid) {
    if (root_page_id_ == kInvalidPageId) {
        return Status::error(StatusCode::Internal, "индекс без корневой страницы");
    }
    auto inserted = insert_recursive(buffer_pool_, root_page_id_, key, rid, unique_);
    if (!inserted.ok()) {
        return inserted.status();
    }
    if (!inserted.value().split) {
        return Status::success();
    }

    Node root;
    root.leaf = false;
    root.key_type = key_type_;
    root.link = root_page_id_;
    NodeEntry separator;
    separator.key = std::move(inserted.value().key);
    separator.child = inserted.value().right_page;
    root.entries.push_back(std::move(separator));

    auto root_page = allocate_node(buffer_pool_, root);
    if (!root_page.ok()) {
        return root_page.status();
    }
    root_page_id_ = root_page.value();
    return Status::success();
}

/// Удалить пару ключ + RID.
Status BPlusTree::remove(const Value& key, RID rid) {
    if (root_page_id_ == kInvalidPageId) {
        return Status::error(StatusCode::Internal, "индекс без корневой страницы");
    }
    auto removed = remove_recursive(buffer_pool_, root_page_id_, key, rid, true);
    if (!removed.ok()) {
        return removed.status();
    }

    auto loaded = load_node(buffer_pool_, root_page_id_);
    if (!loaded.ok()) {
        return loaded.status();
    }
    Node root = std::move(loaded).value();
    if (!root.leaf && root.entries.empty()) {
        const std::uint32_t old_root = root_page_id_;
        if (root.link != kInvalidPageId) {
            root_page_id_ = root.link;
            return buffer_pool_.delete_page(old_root);
        }
        Node fresh;
        fresh.leaf = true;
        fresh.key_type = key_type_;
        fresh.link = kInvalidPageId;
        auto fresh_page = allocate_node(buffer_pool_, fresh);
        if (!fresh_page.ok()) {
            return fresh_page.status();
        }
        root_page_id_ = fresh_page.value();
        return buffer_pool_.delete_page(old_root);
    }
    return Status::success();
}

/// Собрать страницы дерева.
Result<std::vector<std::uint32_t>> BPlusTree::page_ids() {
    if (root_page_id_ == kInvalidPageId) {
        return std::vector<std::uint32_t>{};
    }

    std::vector<std::uint32_t> result;
    std::vector<std::uint32_t> stack{root_page_id_};
    std::unordered_set<std::uint32_t> visited;
    while (!stack.empty()) {
        const std::uint32_t page_id = stack.back();
        stack.pop_back();
        if (!visited.insert(page_id).second) {
            continue;
        }
        auto loaded = load_node(buffer_pool_, page_id);
        if (!loaded.ok()) {
            return loaded.status();
        }
        const Node& node = loaded.value();
        result.push_back(page_id);
        if (node.leaf) {
            if (node.link != kInvalidPageId) {
                stack.push_back(node.link);
            }
        } else {
            if (node.link != kInvalidPageId) {
                stack.push_back(node.link);
            }
            for (const NodeEntry& entry : node.entries) {
                if (entry.child != kInvalidPageId) {
                    stack.push_back(entry.child);
                }
            }
        }
    }
    return result;
}

}  // namespace minidb
