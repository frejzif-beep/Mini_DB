// MiniDB — журнал упреждающей записи (WAL)
//
//  Append-only файл с записями Begin/Commit/Abort/PageUpdate. Каждая запись
//  содержит LSN, id транзакции и CRC32; обрыв последней записи (torn write)
//  определяется по неполной длине или несовпадению CRC и отбрасывается.
//  Для изменения страницы хранятся образы «до» и «после» — их достаточно
//  для redo зафиксированных и undo незафиксированных транзакций.

#pragma once

#include "minidb/common/constants.hpp"
#include "minidb/common/result.hpp"

#include <cstdint>
#include <cstdio>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace minidb {

/// Вид записи журнала.
enum class WalRecordType : std::uint8_t {
    Begin = 1,      ///< начало транзакции
    Commit = 2,     ///< фиксация транзакции
    Abort = 3,      ///< откат транзакции
    PageUpdate = 4, ///< изменение страницы (образы «до» и «после»)
};

/// Прочитанная запись журнала.
struct WalRecord {
    std::uint64_t lsn = 0;
    WalRecordType type = WalRecordType::Begin;
    std::uint32_t txn_id = 0;
    std::uint32_t page_id = kInvalidPageId;
    std::vector<std::uint8_t> before;
    std::vector<std::uint8_t> after;
};

/// Журнал упреждающей записи.
class WriteAheadLog {
public:
    /// Открыть журнал; `truncate` очищает существующий файл.
    [[nodiscard]] static Result<std::unique_ptr<WriteAheadLog>> open(const std::string& path,
                                                                     bool truncate);

    /// Закрыть файл журнала.
    ~WriteAheadLog();

    WriteAheadLog(const WriteAheadLog&) = delete;
    WriteAheadLog& operator=(const WriteAheadLog&) = delete;

    /// Записать начало транзакции.
    [[nodiscard]] Status log_begin(std::uint32_t txn_id);

    /// Записать фиксацию транзакции.
    [[nodiscard]] Status log_commit(std::uint32_t txn_id);

    /// Записать откат транзакции.
    [[nodiscard]] Status log_abort(std::uint32_t txn_id);

    /// Записать изменение страницы (образы «до» и «после»).
    [[nodiscard]] Status log_update(std::uint32_t txn_id, std::uint32_t page_id,
                                    std::span<const std::uint8_t> before,
                                    std::span<const std::uint8_t> after);

    /// Сбросить буферы файла журнала на диск.
    [[nodiscard]] Status sync();

    /// Очистить журнал (после checkpoint или успешного восстановления).
    [[nodiscard]] Status reset();

    /// Прочитать все целые записи (обрыв хвоста игнорируется).
    [[nodiscard]] Result<std::vector<WalRecord>> read_all() const;

    /// Следующий LSN.
    [[nodiscard]] std::uint64_t next_lsn() const noexcept { return next_lsn_; }

    /// Путь к файлу журнала.
    [[nodiscard]] const std::string& path() const noexcept { return path_; }

private:
    /// Создать объект вокруг открытого файла.
    WriteAheadLog(std::FILE* file, std::string path);

    /// Дописать одну запись.
    [[nodiscard]] Status append(WalRecordType type, std::uint32_t txn_id,
                                std::uint32_t page_id, std::span<const std::uint8_t> payload);

    std::FILE* file_ = nullptr;
    std::string path_;
    std::uint64_t next_lsn_ = 1;
};

}  // namespace minidb
