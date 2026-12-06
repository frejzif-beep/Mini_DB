// MiniDB — менеджер файла БД
//
//  Открывает/создаёт один файл *.mdb, читает и пишет страницы по номеру,
//  растит файл при аллокации, хранит заголовок БД (magic, версия, число
//  страниц, корень каталога) и делает fsync при сбросе на диск.

#pragma once

#include "minidb/common/result.hpp"
#include "minidb/storage/page.hpp"

#include <cstdint>
#include <cstdio>
#include <memory>
#include <span>
#include <string>

namespace minidb {

/// Чтение и запись страниц одного файла БД.
class DiskManager {
public:
    /// Открыть существующий файл или создать новый.
    ///
    /// `create_new == true` запрещает открывать уже существующий файл.
    [[nodiscard]] static Result<std::unique_ptr<DiskManager>> open(const std::string& path,
                                                                   bool create_new);

    /// Сбросить заголовок и закрыть файл.
    ~DiskManager();

    DiskManager(const DiskManager&) = delete;
    DiskManager& operator=(const DiskManager&) = delete;

    /// Прочитать страницу по номеру с проверкой checksum.
    [[nodiscard]] Status read_page(std::uint32_t page_id, Page& page) const;

    /// Записать страницу; при необходимости расширить файл.
    [[nodiscard]] Status write_page(std::uint32_t page_id, const Page& page);

    /// Выделить новую нулевую страницу и вернуть её номер.
    [[nodiscard]] Result<std::uint32_t> allocate_page();

    /// Сбросить заголовок БД и выполнить fsync.
    [[nodiscard]] Status flush();

    /// Число страниц в файле, включая страницу 0.
    [[nodiscard]] std::uint32_t page_count() const noexcept { return page_count_; }

    /// Корневая страница каталога (kInvalidPageId, если каталог пуст).
    [[nodiscard]] std::uint32_t catalog_root_page_id() const noexcept { return catalog_root_; }

    /// Задать корневую страницу каталога.
    [[nodiscard]] Status set_catalog_root_page_id(std::uint32_t page_id);

    /// Вернуть страницу в список свободных (для повторного использования).
    [[nodiscard]] Status free_page(std::uint32_t page_id);

    /// Голова списка свободных страниц.
    [[nodiscard]] std::uint32_t free_list_head() const noexcept { return free_list_head_; }

    /// Восстановить страницу из образа (recovery); при необходимости расширяет файл.
    [[nodiscard]] Status restore_page(std::uint32_t page_id,
                                      std::span<const std::uint8_t> bytes);

    /// Пересчитать `page_count` по размеру файла и записать заголовок.
    [[nodiscard]] Status repair_header();

    /// Путь к файлу БД.
    [[nodiscard]] const std::string& path() const noexcept { return path_; }

private:
    /// Создать объект вокруг уже открытого файла.
    DiskManager(std::FILE* file, std::string path);

    /// Создать заголовок нового файла.
    [[nodiscard]] Status initialize_header();

    /// Прочитать и проверить заголовок существующего файла.
    [[nodiscard]] Status read_header();

    /// Записать страницу 0 из текущих полей.
    [[nodiscard]] Status write_header_page();

    /// Прочитать ровно одну страницу без проверки.
    [[nodiscard]] Status read_raw(std::uint32_t page_id, std::uint8_t* buffer) const;

    /// Записать ровно одну страницу без изменения счётчиков.
    [[nodiscard]] Status write_raw(std::uint32_t page_id, const std::uint8_t* buffer);

    /// Проверить checksum прочитанной страницы.
    [[nodiscard]] Status verify_checksum(const std::uint8_t* buffer) const;

    std::FILE* file_ = nullptr;
    std::string path_;
    std::uint32_t page_count_ = 0;
    std::uint32_t catalog_root_ = kInvalidPageId;
    std::uint32_t free_list_head_ = kInvalidPageId;
    bool header_dirty_ = false;
};

}  // namespace minidb
