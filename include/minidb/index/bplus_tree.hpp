// MiniDB — B+Tree-индекс
//
//  Дисковый B+Tree над одной колонкой таблицы. Внутренние узлы хранят
//  разделители и ссылки на детей, листья — ключи и RID строк, а также
//  ссылку на следующий лист для диапазонного скана. Корневая страница
//  хранится в каталоге; при split корня она меняется.

#pragma once

#include "minidb/common/result.hpp"
#include "minidb/common/type_id.hpp"
#include "minidb/common/value.hpp"
#include "minidb/storage/buffer_pool.hpp"
#include "minidb/storage/table_heap.hpp"

#include <cstdint>
#include <optional>
#include <vector>

namespace minidb {

/// B+Tree: точечный поиск, диапазон, вставка и удаление.
class BPlusTree {
public:
    /// Привязать индекс к существующему корню.
    BPlusTree(BufferPoolManager& buffer_pool, std::uint32_t root_page_id, TypeId key_type,
              bool unique);

    /// Создать пустое дерево из одного листа; вернуть корневую страницу.
    [[nodiscard]] static Result<std::uint32_t> create(BufferPoolManager& buffer_pool,
                                                      TypeId key_type);

    /// Найти первый RID по ключу.
    [[nodiscard]] Result<std::optional<RID>> find(const Value& key);

    /// Собрать RID в диапазоне; nullptr означает «без границы».
    [[nodiscard]] Result<std::vector<RID>> range(const Value* low, const Value* high);

    /// Вставить ключ и RID; для уникального индекса повтор ключа — ошибка.
    [[nodiscard]] Status insert(const Value& key, RID rid);

    /// Удалить конкретную пару ключ + RID.
    [[nodiscard]] Status remove(const Value& key, RID rid);

    /// Собрать номера всех страниц дерева (для DROP INDEX/TABLE).
    [[nodiscard]] Result<std::vector<std::uint32_t>> page_ids();

    /// Текущая корневая страница (меняется после split корня).
    [[nodiscard]] std::uint32_t root_page_id() const noexcept { return root_page_id_; }

    /// Тип ключа.
    [[nodiscard]] TypeId key_type() const noexcept { return key_type_; }

    /// Уникальный ли индекс.
    [[nodiscard]] bool unique() const noexcept { return unique_; }

private:
    BufferPoolManager& buffer_pool_;
    std::uint32_t root_page_id_ = kInvalidPageId;
    TypeId key_type_ = TypeId::Invalid;
    bool unique_ = false;
};

}  // namespace minidb
