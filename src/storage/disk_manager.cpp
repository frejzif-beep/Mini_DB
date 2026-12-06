// MiniDB — реализация менеджера файла БД
//
//  Файл состоит из страниц по 4096 байт. Страница 0 — заголовок с magic
//  "MINIDB01", версией формата, числом страниц и корнем каталога.
//  Каждая страница снабжается CRC32; при чтении checksum проверяется.

#include "minidb/storage/disk_manager.hpp"

#include "minidb/common/byte_io.hpp"
#include "minidb/common/constants.hpp"
#include "minidb/storage/checksum.hpp"

#include <array>
#include <cstring>
#include <filesystem>
#include <format>
#include <utility>

#if defined(_WIN32)
#include <io.h>
#else
#include <unistd.h>
#endif

namespace minidb {
namespace {

/// Версия формата файла MiniDB.
constexpr std::uint32_t kFormatVersion = 1;

/// Магия файла.
constexpr char kMagic[8] = {'M', 'I', 'N', 'I', 'D', 'B', '0', '1'};

/// Смещения полей страницы-заголовка (после общего 32-байтного заголовка).
constexpr std::size_t kMagicOffset = 32;
constexpr std::size_t kVersionOffset = 40;
constexpr std::size_t kPageSizeOffset = 44;
constexpr std::size_t kPageCountOffset = 48;
constexpr std::size_t kCatalogRootOffset = 52;
constexpr std::size_t kHeaderFlagsOffset = 56;
constexpr std::size_t kFreeListOffset = 60;

/// Синхронизировать файл с диском.
void sync_file(std::FILE* file) {
#if defined(_WIN32)
    (void)_commit(_fileno(file));
#else
    (void)fsync(fileno(file));
#endif
}

/// Посчитать checksum и записать его в байты страницы.
void set_page_checksum(std::array<std::uint8_t, kPageSize>& bytes) {
    store_u32(bytes.data() + kPageChecksumOffset, 0);
    const std::uint32_t checksum =
        crc32(std::span<const std::uint8_t>(bytes.data(), bytes.size()));
    store_u32(bytes.data() + kPageChecksumOffset, checksum);
}

}  // namespace

/// Создать объект вокруг открытого файла.
DiskManager::DiskManager(std::FILE* file, std::string path)
    : file_(file), path_(std::move(path)) {}

/// Открыть существующий файл или создать новый.
Result<std::unique_ptr<DiskManager>> DiskManager::open(const std::string& path, bool create_new) {
    std::error_code error;
    const bool exists = std::filesystem::exists(path, error);
    if (create_new && exists) {
        return Status::error(StatusCode::FileExists,
                             std::format("файл БД \"{}\" уже существует", path));
    }

    const std::filesystem::path fs_path(path);
    if (fs_path.has_parent_path()) {
        std::filesystem::create_directories(fs_path.parent_path(), error);
    }

    std::FILE* file = std::fopen(path.c_str(), exists ? "r+b" : "w+b");
    if (file == nullptr) {
        return Status::error(StatusCode::IoError,
                             std::format("не удалось открыть файл БД \"{}\"", path));
    }

    std::unique_ptr<DiskManager> manager(new DiskManager(file, path));
    const Status status = exists ? manager->read_header() : manager->initialize_header();
    if (!status.ok()) {
        return status;
    }
    return manager;
}

/// Закрыть файл, предварительно сбросив заголовок.
DiskManager::~DiskManager() {
    if (file_ != nullptr) {
        (void)flush();
        std::fclose(file_);
        file_ = nullptr;
    }
}

/// Создать заголовок нового файла.
Status DiskManager::initialize_header() {
    page_count_ = 1;
    catalog_root_ = kInvalidPageId;
    free_list_head_ = kInvalidPageId;
    header_dirty_ = true;
    return flush();
}

/// Прочитать и проверить заголовок существующего файла.
Status DiskManager::read_header() {
    std::array<std::uint8_t, kPageSize> buffer{};
    const Status read = read_raw(0, buffer.data());
    if (!read.ok()) {
        return read;
    }

    const Status checksum = verify_checksum(buffer.data());
    if (!checksum.ok()) {
        return checksum;
    }

    if (std::memcmp(buffer.data() + kMagicOffset, kMagic, sizeof(kMagic)) != 0) {
        return Status::error(StatusCode::FileCorrupted,
                             std::format("файл \"{}\" не является базой MiniDB", path_));
    }

    const std::uint32_t version = load_u32(buffer.data() + kVersionOffset);
    if (version != kFormatVersion) {
        return Status::error(StatusCode::FileCorrupted,
                             std::format("неподдерживаемая версия формата {} (ожидалась {})", version,
                                         kFormatVersion));
    }

    const std::uint32_t page_size = load_u32(buffer.data() + kPageSizeOffset);
    if (page_size != kPageSize) {
        return Status::error(StatusCode::FileCorrupted,
                             std::format("размер страницы {} не поддерживается", page_size));
    }

    page_count_ = load_u32(buffer.data() + kPageCountOffset);
    catalog_root_ = load_u32(buffer.data() + kCatalogRootOffset);
    const std::uint32_t free_head_encoded = load_u32(buffer.data() + kFreeListOffset);
    free_list_head_ =
        free_head_encoded == 0 ? kInvalidPageId : static_cast<std::uint32_t>(free_head_encoded - 1);
    if (page_count_ == 0) {
        return Status::error(StatusCode::FileCorrupted, "заголовок БД содержит 0 страниц");
    }
    if (free_list_head_ != kInvalidPageId && free_list_head_ >= page_count_) {
        return Status::error(StatusCode::FileCorrupted,
                             "голова списка свободных страниц вне файла");
    }

    std::error_code error;
    const auto file_size = std::filesystem::file_size(path_, error);
    if (!error && file_size < static_cast<std::uintmax_t>(page_count_) * kPageSize) {
        return Status::error(StatusCode::FileCorrupted,
                             std::format("файл короче заявленных {} страниц", page_count_));
    }

    header_dirty_ = false;
    return Status::success();
}

/// Записать страницу 0 из текущих полей.
Status DiskManager::write_header_page() {
    std::array<std::uint8_t, kPageSize> bytes{};
    Page header;
    header.set_page_id(0);
    header.set_type(PageType::Header);
    std::memcpy(header.data() + kMagicOffset, kMagic, sizeof(kMagic));
    store_u32(header.data() + kVersionOffset, kFormatVersion);
    store_u32(header.data() + kPageSizeOffset, static_cast<std::uint32_t>(kPageSize));
    store_u32(header.data() + kPageCountOffset, page_count_);
    store_u32(header.data() + kCatalogRootOffset, catalog_root_);
    store_u32(header.data() + kHeaderFlagsOffset, 0);
    const std::uint32_t free_head_encoded =
        free_list_head_ == kInvalidPageId ? 0 : free_list_head_ + 1;
    store_u32(header.data() + kFreeListOffset, free_head_encoded);
    std::memcpy(bytes.data(), header.data(), kPageSize);
    set_page_checksum(bytes);

    const Status written = write_raw(0, bytes.data());
    if (written.ok()) {
        header_dirty_ = false;
    }
    return written;
}

/// Проверить checksum страницы.
Status DiskManager::verify_checksum(const std::uint8_t* buffer) const {
    const std::uint32_t stored = load_u32(buffer + kPageChecksumOffset);
    if (stored == 0) {
        return Status::success();
    }
    const std::uint32_t actual =
        page_checksum(std::span<const std::uint8_t>(buffer, kPageSize));
    if (stored != actual) {
        return Status::error(StatusCode::FileCorrupted,
                             std::format("checksum страницы не совпадает ({} != {})", stored,
                                         actual));
    }
    return Status::success();
}

/// Прочитать страницу без проверки.
Status DiskManager::read_raw(std::uint32_t page_id, std::uint8_t* buffer) const {
    const long offset = static_cast<long>(page_id) * static_cast<long>(kPageSize);
    if (std::fseek(file_, offset, SEEK_SET) != 0) {
        return Status::error(StatusCode::IoError,
                             std::format("не удалось перейти к странице {}", page_id));
    }
    if (std::fread(buffer, 1, kPageSize, file_) != kPageSize) {
        return Status::error(StatusCode::IoError,
                             std::format("не удалось прочитать страницу {}", page_id));
    }
    return Status::success();
}

/// Записать страницу без изменения счётчиков.
Status DiskManager::write_raw(std::uint32_t page_id, const std::uint8_t* buffer) {
    const long offset = static_cast<long>(page_id) * static_cast<long>(kPageSize);
    if (std::fseek(file_, offset, SEEK_SET) != 0) {
        return Status::error(StatusCode::IoError,
                             std::format("не удалось перейти к странице {}", page_id));
    }
    if (std::fwrite(buffer, 1, kPageSize, file_) != kPageSize) {
        return Status::error(StatusCode::IoError,
                             std::format("не удалось записать страницу {}", page_id));
    }
    return Status::success();
}

/// Прочитать страницу с проверкой границ и checksum.
Status DiskManager::read_page(std::uint32_t page_id, Page& page) const {
    if (page_id >= page_count_) {
        return Status::error(StatusCode::PageNotFound,
                             std::format("страница {} вне файла (всего {})", page_id, page_count_));
    }

    std::array<std::uint8_t, kPageSize> buffer{};
    const Status read = read_raw(page_id, buffer.data());
    if (!read.ok()) {
        return read;
    }
    const Status checksum = verify_checksum(buffer.data());
    if (!checksum.ok()) {
        return checksum;
    }
    std::memcpy(page.data(), buffer.data(), kPageSize);
    return Status::success();
}

/// Записать страницу и при необходимости расширить файл.
Status DiskManager::write_page(std::uint32_t page_id, const Page& page) {
    if (page_id > page_count_) {
        return Status::error(StatusCode::Internal,
                             std::format("нельзя писать страницу {}: в файле только {}", page_id,
                                         page_count_));
    }

    std::array<std::uint8_t, kPageSize> bytes{};
    std::memcpy(bytes.data(), page.data(), kPageSize);
    set_page_checksum(bytes);

    const Status written = write_raw(page_id, bytes.data());
    if (!written.ok()) {
        return written;
    }
    if (page_id == page_count_) {
        ++page_count_;
        header_dirty_ = true;
    }
    return Status::success();
}

/// Выделить страницу: сначала из free list, иначе в конце файла.
Result<std::uint32_t> DiskManager::allocate_page() {
    if (free_list_head_ != kInvalidPageId) {
        const std::uint32_t page_id = free_list_head_;
        Page freed;
        const Status read = read_page(page_id, freed);
        if (!read.ok()) {
            return read;
        }
        free_list_head_ = freed.next_page_id();
        header_dirty_ = true;

        Page page;
        page.set_page_id(page_id);
        page.set_type(PageType::TableData);
        const Status written = write_page(page_id, page);
        if (!written.ok()) {
            return written;
        }
        return page_id;
    }

    const std::uint32_t page_id = page_count_;
    Page page;
    page.set_page_id(page_id);
    page.set_type(PageType::TableData);
    const Status written = write_page(page_id, page);
    if (!written.ok()) {
        return written;
    }
    return page_id;
}

/// Вернуть страницу в список свободных.
Status DiskManager::free_page(std::uint32_t page_id) {
    if (page_id == 0 || page_id >= page_count_) {
        return Status::error(StatusCode::PageNotFound,
                             std::format("нельзя освободить страницу {}", page_id));
    }

    Page page;
    page.set_page_id(page_id);
    page.set_type(PageType::TableData);
    page.set_next_page_id(free_list_head_);
    const Status written = write_page(page_id, page);
    if (!written.ok()) {
        return written;
    }
    free_list_head_ = page_id;
    header_dirty_ = true;
    return Status::success();
}

/// Сбросить заголовок и выполнить fsync.
Status DiskManager::flush() {
    if (header_dirty_) {
        const Status written = write_header_page();
        if (!written.ok()) {
            return written;
        }
    }
    if (std::fflush(file_) != 0) {
        return Status::error(StatusCode::IoError, "не удалось сбросить буферы файла БД");
    }
    sync_file(file_);
    return Status::success();
}

/// Восстановить страницу из образа (recovery).
Status DiskManager::restore_page(std::uint32_t page_id,
                                 std::span<const std::uint8_t> bytes) {
    if (bytes.size() != kPageSize) {
        return Status::error(StatusCode::InvalidArgument,
                             "образ страницы для восстановления должен быть 4096 байт");
    }
    std::array<std::uint8_t, kPageSize> buffer{};
    std::memcpy(buffer.data(), bytes.data(), kPageSize);
    set_page_checksum(buffer);

    const Status written = write_raw(page_id, buffer.data());
    if (!written.ok()) {
        return written;
    }
    if (page_id >= page_count_) {
        page_count_ = page_id + 1;
        header_dirty_ = true;
    }
    return Status::success();
}

/// Пересчитать `page_count` по размеру файла и записать заголовок.
Status DiskManager::repair_header() {
    std::error_code error;
    const auto file_size = std::filesystem::file_size(path_, error);
    if (!error && file_size >= kPageSize) {
        const auto pages = static_cast<std::uint32_t>(file_size / kPageSize);
        if (pages > page_count_) {
            page_count_ = pages;
        }
    }
    header_dirty_ = true;
    return flush();
}

/// Задать корневую страницу каталога.
Status DiskManager::set_catalog_root_page_id(std::uint32_t page_id) {
    if (catalog_root_ == page_id) {
        return Status::success();
    }
    catalog_root_ = page_id;
    header_dirty_ = true;
    return Status::success();
}

}  // namespace minidb
