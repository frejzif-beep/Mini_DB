// MiniDB — буферный пул страниц
//
//  Кэш фиксированного размера: pin/unpin, грязные страницы, вытеснение
//  по алгоритму Clock. Страница, у которой pin_count > 0, вытеснять нельзя.
//  Все чтения/записи страниц идут через DiskManager.

#pragma once

#include "minidb/common/result.hpp"
#include "minidb/storage/disk_manager.hpp"
#include "minidb/storage/page.hpp"

#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace minidb {

class WriteAheadLog;

/// Кэш страниц с вытеснением Clock.
class BufferPoolManager {
public:
    /// Создать пул на `pool_size` страниц.
    BufferPoolManager(DiskManager& disk, std::size_t pool_size);

    /// Взять страницу в кэш и закрепить её. Возвращает указатель на Page.
    [[nodiscard]] Result<Page*> fetch_page(std::uint32_t page_id);

    /// Выделить новую страницу и закрепить её.
    [[nodiscard]] Result<Page*> new_page(std::uint32_t& page_id);

    /// Отпустить страницу; `dirty` отмечает её как изменённую.
    [[nodiscard]] Status unpin_page(std::uint32_t page_id, bool dirty);

    /// Записать конкретную страницу на диск.
    [[nodiscard]] Status flush_page(std::uint32_t page_id);

    /// Записать все грязные страницы.
    [[nodiscard]] Status flush_all();

    /// Убрать страницу из кэша и вернуть её в free list.
    [[nodiscard]] Status delete_page(std::uint32_t page_id);

    /// Убрать страницу из кэша без записи на диск (откат транзакции).
    [[nodiscard]] Status discard_page(std::uint32_t page_id);

    /// Подключить журнал WAL (nullptr — выключить).
    void attach_wal(WriteAheadLog* wal) noexcept { wal_ = wal; }

    /// Задать текущую транзакцию (0 — нет активной).
    void set_transaction(std::uint32_t txn_id) noexcept { txn_id_ = txn_id; }

    /// Размер пула в страницах.
    [[nodiscard]] std::size_t pool_size() const noexcept { return frames_.size(); }

    /// Сколько страниц сейчас в кэше.
    [[nodiscard]] std::size_t pages_in_cache() const noexcept { return page_table_.size(); }

    /// Сколько грязных страниц в кэше.
    [[nodiscard]] std::size_t dirty_pages() const noexcept;

    /// Число попаданий в кэш.
    [[nodiscard]] std::uint64_t hits() const noexcept { return hits_; }

    /// Число промахов.
    [[nodiscard]] std::uint64_t misses() const noexcept { return misses_; }

    /// Обращения к DiskManager.
    [[nodiscard]] DiskManager& disk() noexcept { return disk_; }

private:
    /// Один кадр кэша.
    struct Frame {
        Page page;
        std::uint32_t page_id = kInvalidPageId;
        int pin_count = 0;
        bool valid = false;
        bool dirty = false;
        bool referenced = false;
        std::vector<std::uint8_t> before_image;  ///< образ страницы до изменения (WAL)
        bool before_valid = false;
    };

    /// Найти свободный/вытесняемый кадр.
    [[nodiscard]] Result<std::size_t> acquire_frame();

    /// Индекс кадра для страницы, если она в кэше.
    [[nodiscard]] std::size_t* find_frame(std::uint32_t page_id);

    DiskManager& disk_;
    std::vector<Frame> frames_;
    /// Запомнить образ страницы «до» для WAL, если он ещё не запомнен.
    void capture_before_image(Frame& frame);

    std::unordered_map<std::uint32_t, std::size_t> page_table_;
    std::size_t clock_hand_ = 0;
    std::uint64_t hits_ = 0;
    std::uint64_t misses_ = 0;
    WriteAheadLog* wal_ = nullptr;
    std::uint32_t txn_id_ = 0;
};

}  // namespace minidb
