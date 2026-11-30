// MiniDB — heap таблицы
//
//  Цепочка slotted-страниц, в которых лежат кортежи одной таблицы. Умеет
//  вставлять кортеж в первую страницу с местом, сканировать все строки,
//  считать их и удалять по RID. Первая страница хранится в каталоге.

#pragma once

#include "minidb/common/result.hpp"
#include "minidb/storage/buffer_pool.hpp"
#include "minidb/storage/free_space_map.hpp"

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace minidb {

/// Адрес кортежа: страница и слот.
struct RID {
    std::uint32_t page_id = kInvalidPageId;
    std::uint16_t slot = 0;
};

/// Прочитанный кортеж вместе с адресом.
struct StoredTuple {
    RID rid;
    std::vector<std::uint8_t> data;
};

/// Результат полного сканирования таблицы.
struct TableScan {
    std::vector<StoredTuple> tuples;
    std::uint32_t pages_read = 0;
};

/// Набор страниц с кортежами одной таблицы.
class TableHeap {
public:
    /// Привязать heap к пулу; при наличии первой страницы построить карту места.
    TableHeap(BufferPoolManager& buffer_pool, std::uint32_t first_page_id = kInvalidPageId);

    /// Вставить кортеж в первую подходящую страницу.
    [[nodiscard]] Result<RID> insert_tuple(std::span<const std::uint8_t> tuple);

    /// Удалить кортеж по RID и перепаковать страницу.
    [[nodiscard]] Status delete_tuple(RID rid);

    /// Прочитать один кортеж по RID (для IndexScan).
    [[nodiscard]] Result<std::vector<std::uint8_t>> get_tuple(RID rid) const;

    /// Прочитать все живые кортежи таблицы.
    [[nodiscard]] Result<TableScan> scan() const;

    /// Посчитать живые кортежи без копирования данных.
    [[nodiscard]] Result<std::uint64_t> count_rows() const;

    /// Собрать номера всех страниц таблицы (для DROP TABLE).
    [[nodiscard]] Result<std::vector<std::uint32_t>> page_ids() const;

    /// Первая страница цепочки.
    [[nodiscard]] std::uint32_t first_page_id() const noexcept { return first_page_id_; }

    /// Задать первую страницу и перестроить карту места.
    [[nodiscard]] Status set_first_page_id(std::uint32_t page_id);

    /// Последняя известная страница цепочки.
    [[nodiscard]] std::uint32_t last_page_id() const noexcept { return last_page_id_; }

    /// Ошибка построения карты при открытии, если была.
    [[nodiscard]] const Status& init_status() const noexcept { return init_status_; }

private:
    /// Пройти цепочку страниц и восстановить FreeSpaceMap.
    [[nodiscard]] Status rebuild();

    /// Выделить новую страницу, связать её с цепочкой и вернуть номер.
    [[nodiscard]] Result<std::uint32_t> allocate_new_page();

    /// Записать ссылку next_page_id в страницу `from`.
    [[nodiscard]] Status link_page(std::uint32_t from, std::uint32_t to);

    BufferPoolManager& buffer_pool_;
    std::uint32_t first_page_id_ = kInvalidPageId;
    std::uint32_t last_page_id_ = kInvalidPageId;
    FreeSpaceMap free_space_;
    Status init_status_;
};

}  // namespace minidb
