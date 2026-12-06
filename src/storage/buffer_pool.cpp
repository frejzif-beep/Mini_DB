// MiniDB — реализация буферного пула
//
//  Clock-вытеснение: у каждого кадра есть бит referenced. При поиске жертвы
//  бит сначала сбрасывается, и только кадр с pin_count == 0 и нулевым битом
//  может быть вытеснен. Грязные страницы перед вытеснением пишутся на диск.

#include "minidb/storage/buffer_pool.hpp"

#include "minidb/txn/write_ahead_log.hpp"

#include <cassert>
#include <format>
#include <span>
#include <utility>

namespace minidb {

/// Запомнить образ страницы «до» для WAL, если он ещё не запомнен.
void BufferPoolManager::capture_before_image(Frame& frame) {
    if (wal_ == nullptr || txn_id_ == 0 || frame.before_valid) {
        return;
    }
    frame.before_image.assign(frame.page.data(), frame.page.data() + kPageSize);
    frame.before_valid = true;
}

/// Создать пул страниц.
BufferPoolManager::BufferPoolManager(DiskManager& disk, std::size_t pool_size)
    : disk_(disk), frames_(pool_size) {
    assert(pool_size > 0 && "буферный пул должен содержать хотя бы одну страницу");
    if (frames_.empty()) {
        frames_.resize(1);
    }
}

/// Найти кадр страницы в таблице.
std::size_t* BufferPoolManager::find_frame(std::uint32_t page_id) {
    const auto found = page_table_.find(page_id);
    return found == page_table_.end() ? nullptr : &found->second;
}

/// Найти кадр для новой страницы.
Result<std::size_t> BufferPoolManager::acquire_frame() {
    const std::size_t frame_count = frames_.size();
    for (std::size_t attempt = 0; attempt < frame_count * 2; ++attempt) {
        Frame& frame = frames_[clock_hand_];
        if (!frame.valid) {
            const std::size_t index = clock_hand_;
            clock_hand_ = (clock_hand_ + 1) % frame_count;
            return index;
        }
        if (frame.pin_count == 0) {
            if (frame.referenced) {
                frame.referenced = false;
            } else {
                if (frame.dirty) {
                    if (wal_ != nullptr && txn_id_ != 0 && frame.before_valid) {
                        const Status logged = wal_->log_update(
                            txn_id_, frame.page_id,
                            std::span<const std::uint8_t>(frame.before_image.data(),
                                                          frame.before_image.size()),
                            std::span<const std::uint8_t>(frame.page.data(), kPageSize));
                        if (!logged.ok()) {
                            return logged;
                        }
                        frame.before_valid = false;
                    }
                    const Status written = disk_.write_page(frame.page_id, frame.page);
                    if (!written.ok()) {
                        return written;
                    }
                }
                page_table_.erase(frame.page_id);
                frame.valid = false;
                frame.dirty = false;
                frame.before_valid = false;
                frame.before_image.clear();
                frame.page_id = kInvalidPageId;
                const std::size_t index = clock_hand_;
                clock_hand_ = (clock_hand_ + 1) % frame_count;
                return index;
            }
        }
        clock_hand_ = (clock_hand_ + 1) % frame_count;
    }

    return Status::error(StatusCode::BufferPoolFull,
                         std::format("все {} страниц буферного пула закреплены", frame_count));
}

/// Взять страницу и закрепить её.
Result<Page*> BufferPoolManager::fetch_page(std::uint32_t page_id) {
    if (std::size_t* index = find_frame(page_id)) {
        Frame& frame = frames_[*index];
        ++frame.pin_count;
        frame.referenced = true;
        ++hits_;
        capture_before_image(frame);
        return &frame.page;
    }

    auto frame_index = acquire_frame();
    if (!frame_index.ok()) {
        return frame_index.status();
    }
    Frame& frame = frames_[frame_index.value()];
    const Status read = disk_.read_page(page_id, frame.page);
    if (!read.ok()) {
        return read;
    }

    frame.page_id = page_id;
    frame.valid = true;
    frame.pin_count = 1;
    frame.dirty = false;
    frame.referenced = true;
    page_table_[page_id] = frame_index.value();
    ++misses_;
    capture_before_image(frame);
    return &frame.page;
}

/// Выделить новую страницу.
Result<Page*> BufferPoolManager::new_page(std::uint32_t& page_id) {
    auto allocated = disk_.allocate_page();
    if (!allocated.ok()) {
        return allocated.status();
    }
    page_id = allocated.value();

    auto frame_index = acquire_frame();
    if (!frame_index.ok()) {
        return frame_index.status();
    }
    Frame& frame = frames_[frame_index.value()];
    frame.page.zero();
    frame.page.set_page_id(page_id);
    frame.page_id = page_id;
    frame.valid = true;
    frame.pin_count = 1;
    frame.dirty = true;
    frame.referenced = true;
    page_table_[page_id] = frame_index.value();
    if (wal_ != nullptr && txn_id_ != 0) {
        frame.before_image.assign(kPageSize, 0);
        frame.before_valid = true;
    }
    return &frame.page;
}

/// Отпустить страницу.
Status BufferPoolManager::unpin_page(std::uint32_t page_id, bool dirty) {
    std::size_t* index = find_frame(page_id);
    if (index == nullptr) {
        return Status::error(StatusCode::PageNotFound,
                             std::format("страница {} не закреплена", page_id));
    }
    Frame& frame = frames_[*index];
    if (frame.pin_count <= 0) {
        return Status::error(StatusCode::Internal,
                             std::format("страница {} отпущена больше раз, чем закреплена",
                                         page_id));
    }
    --frame.pin_count;
    if (dirty) {
        frame.dirty = true;
    }
    if (dirty && wal_ != nullptr && txn_id_ != 0 && frame.before_valid) {
        const Status logged = wal_->log_update(
            txn_id_, page_id,
            std::span<const std::uint8_t>(frame.before_image.data(), frame.before_image.size()),
            std::span<const std::uint8_t>(frame.page.data(), kPageSize));
        if (!logged.ok()) {
            return logged;
        }
        frame.before_valid = false;
    }
    return Status::success();
}

/// Записать страницу на диск.
Status BufferPoolManager::flush_page(std::uint32_t page_id) {
    std::size_t* index = find_frame(page_id);
    if (index == nullptr) {
        return Status::error(StatusCode::PageNotFound,
                             std::format("страница {} отсутствует в кэше", page_id));
    }
    Frame& frame = frames_[*index];
    if (!frame.dirty) {
        return Status::success();
    }
    if (wal_ != nullptr && txn_id_ != 0) {
        const Status synced = wal_->sync();
        if (!synced.ok()) {
            return synced;
        }
    }
    const Status written = disk_.write_page(frame.page_id, frame.page);
    if (written.ok()) {
        frame.dirty = false;
    }
    return written;
}

/// Записать все грязные страницы.
Status BufferPoolManager::flush_all() {
    if (wal_ != nullptr && txn_id_ != 0) {
        const Status synced = wal_->sync();
        if (!synced.ok()) {
            return synced;
        }
    }
    for (Frame& frame : frames_) {
        if (!frame.valid || !frame.dirty) {
            continue;
        }
        const Status written = disk_.write_page(frame.page_id, frame.page);
        if (!written.ok()) {
            return written;
        }
        frame.dirty = false;
    }
    return Status::success();
}

/// Убрать страницу из кэша и вернуть её в free list.
Status BufferPoolManager::delete_page(std::uint32_t page_id) {
    if (std::size_t* index = find_frame(page_id)) {
        Frame& frame = frames_[*index];
        if (frame.pin_count > 0) {
            return Status::error(StatusCode::BufferPoolFull,
                                 std::format("страница {} закреплена и не может быть удалена",
                                             page_id));
        }
        page_table_.erase(page_id);
        frame.valid = false;
        frame.dirty = false;
        frame.pin_count = 0;
        frame.referenced = false;
        frame.page_id = kInvalidPageId;
        frame.page.zero();
    }
    return disk_.free_page(page_id);
}

/// Убрать страницу из кэша без записи на диск (откат транзакции).
Status BufferPoolManager::discard_page(std::uint32_t page_id) {
    std::size_t* index = find_frame(page_id);
    if (index == nullptr) {
        return Status::success();
    }
    Frame& frame = frames_[*index];
    if (frame.pin_count > 0) {
        return Status::error(StatusCode::BufferPoolFull,
                             std::format("страница {} закреплена и не может быть отброшена",
                                         page_id));
    }
    page_table_.erase(page_id);
    frame.valid = false;
    frame.dirty = false;
    frame.pin_count = 0;
    frame.referenced = false;
    frame.before_valid = false;
    frame.before_image.clear();
    frame.page_id = kInvalidPageId;
    frame.page.zero();
    return Status::success();
}

/// Сколько грязных страниц.
std::size_t BufferPoolManager::dirty_pages() const noexcept {
    std::size_t count = 0;
    for (const Frame& frame : frames_) {
        if (frame.valid && frame.dirty) {
            ++count;
        }
    }
    return count;
}

}  // namespace minidb
