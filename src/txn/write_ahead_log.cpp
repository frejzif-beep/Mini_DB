// MiniDB — реализация журнала упреждающей записи
//
//  Формат записи: magic(u32), type(u8), txn(u32), page_id(u32),
//  payload_size(u32), lsn(u64), payload, crc32(u32). CRC считается по всем
//  байтам записи до самого поля CRC. Чтение останавливается на первой
//  неполной или повреждённой записи — это torn write в хвосте журнала.

#include "minidb/txn/write_ahead_log.hpp"

#include "minidb/common/byte_io.hpp"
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

/// Магия записи журнала ("WAL1").
constexpr std::uint32_t kRecordMagic = 0x57414C31u;

/// Размер фиксированной части записи: magic(4)+type(1)+txn(4)+page(4)+size(4)+lsn(8).
constexpr std::size_t kRecordHeaderSize = 25;

/// Синхронизировать файл журнала с диском.
void sync_file(std::FILE* file) {
#if defined(_WIN32)
    (void)_commit(_fileno(file));
#else
    (void)fsync(fileno(file));
#endif
}

}  // namespace

/// Создать объект вокруг открытого файла.
WriteAheadLog::WriteAheadLog(std::FILE* file, std::string path)
    : file_(file), path_(std::move(path)) {}

/// Открыть журнал.
Result<std::unique_ptr<WriteAheadLog>> WriteAheadLog::open(const std::string& path,
                                                           bool truncate) {
    const std::filesystem::path fs_path(path);
    std::error_code error;
    if (fs_path.has_parent_path()) {
        std::filesystem::create_directories(fs_path.parent_path(), error);
    }

    std::FILE* file = std::fopen(path.c_str(), truncate ? "w+b" : "r+b");
    if (file == nullptr && !truncate) {
        file = std::fopen(path.c_str(), "w+b");
    }
    if (file == nullptr) {
        return Status::error(StatusCode::IoError,
                             std::format("не удалось открыть журнал WAL \"{}\"", path));
    }
    return std::unique_ptr<WriteAheadLog>(new WriteAheadLog(file, path));
}

/// Закрыть файл журнала.
WriteAheadLog::~WriteAheadLog() {
    if (file_ != nullptr) {
        std::fclose(file_);
        file_ = nullptr;
    }
}

/// Дописать одну запись.
Status WriteAheadLog::append(WalRecordType type, std::uint32_t txn_id,
                             std::uint32_t page_id, std::span<const std::uint8_t> payload) {
    std::vector<std::uint8_t> buffer(kRecordHeaderSize + payload.size() + 4, 0);
    store_u32(buffer.data(), kRecordMagic);
    buffer[4] = static_cast<std::uint8_t>(type);
    store_u32(buffer.data() + 5, txn_id);
    store_u32(buffer.data() + 9, page_id);
    store_u32(buffer.data() + 13, static_cast<std::uint32_t>(payload.size()));
    store_u64(buffer.data() + 17, next_lsn_);
    if (!payload.empty()) {
        std::memcpy(buffer.data() + kRecordHeaderSize, payload.data(), payload.size());
    }
    const std::uint32_t crc =
        crc32(std::span<const std::uint8_t>(buffer.data(), kRecordHeaderSize + payload.size()));
    store_u32(buffer.data() + kRecordHeaderSize + payload.size(), crc);

    if (std::fwrite(buffer.data(), 1, buffer.size(), file_) != buffer.size()) {
        return Status::error(StatusCode::IoError, "не удалось записать запись в журнал WAL");
    }
    ++next_lsn_;
    return Status::success();
}

/// Записать начало транзакции.
Status WriteAheadLog::log_begin(std::uint32_t txn_id) {
    return append(WalRecordType::Begin, txn_id, kInvalidPageId, {});
}

/// Записать фиксацию транзакции.
Status WriteAheadLog::log_commit(std::uint32_t txn_id) {
    return append(WalRecordType::Commit, txn_id, kInvalidPageId, {});
}

/// Записать откат транзакции.
Status WriteAheadLog::log_abort(std::uint32_t txn_id) {
    return append(WalRecordType::Abort, txn_id, kInvalidPageId, {});
}

/// Записать изменение страницы.
Status WriteAheadLog::log_update(std::uint32_t txn_id, std::uint32_t page_id,
                                 std::span<const std::uint8_t> before,
                                 std::span<const std::uint8_t> after) {
    std::vector<std::uint8_t> payload;
    payload.reserve(before.size() + after.size());
    payload.insert(payload.end(), before.begin(), before.end());
    payload.insert(payload.end(), after.begin(), after.end());
    return append(WalRecordType::PageUpdate, txn_id, page_id, payload);
}

/// Сбросить буферы файла журнала на диск.
Status WriteAheadLog::sync() {
    if (std::fflush(file_) != 0) {
        return Status::error(StatusCode::IoError, "не удалось сбросить буферы журнала WAL");
    }
    sync_file(file_);
    return Status::success();
}

/// Очистить журнал.
Status WriteAheadLog::reset() {
    std::FILE* file = std::freopen(path_.c_str(), "w+b", file_);
    if (file == nullptr) {
        return Status::error(StatusCode::IoError,
                             std::format("не удалось очистить журнал WAL \"{}\"", path_));
    }
    file_ = file;
    next_lsn_ = 1;
    return sync();
}

/// Прочитать все целые записи.
Result<std::vector<WalRecord>> WriteAheadLog::read_all() const {
    std::vector<WalRecord> records;
    if (std::fseek(file_, 0, SEEK_SET) != 0) {
        return Status::error(StatusCode::IoError, "не удалось перейти к началу журнала WAL");
    }

    std::array<std::uint8_t, kRecordHeaderSize> header{};
    while (true) {
        const std::size_t read = std::fread(header.data(), 1, header.size(), file_);
        if (read == 0) {
            break;
        }
        if (read != header.size()) {
            break;  // torn write в заголовке
        }
        if (load_u32(header.data()) != kRecordMagic) {
            break;
        }

        const std::uint32_t payload_size = load_u32(header.data() + 13);
        if (payload_size > 16u * 1024u * 1024u) {
            break;  // явно повреждённая запись
        }

        std::vector<std::uint8_t> payload(payload_size, 0);
        if (payload_size > 0 &&
            std::fread(payload.data(), 1, payload_size, file_) != payload_size) {
            break;  // torn write в полезной нагрузке
        }
        std::array<std::uint8_t, 4> crc_bytes{};
        if (std::fread(crc_bytes.data(), 1, crc_bytes.size(), file_) != crc_bytes.size()) {
            break;  // torn write в CRC
        }

        std::vector<std::uint8_t> all(header.begin(), header.end());
        all.insert(all.end(), payload.begin(), payload.end());
        const std::uint32_t expected = load_u32(crc_bytes.data());
        if (crc32(std::span<const std::uint8_t>(all.data(), all.size())) != expected) {
            break;  // повреждённая запись
        }

        WalRecord record;
        record.lsn = load_u64(header.data() + 17);
        record.type = static_cast<WalRecordType>(header[4]);
        record.txn_id = load_u32(header.data() + 5);
        record.page_id = load_u32(header.data() + 9);
        if (record.type == WalRecordType::PageUpdate && payload.size() % 2 == 0) {
            const std::size_t half = payload.size() / 2;
            record.before.assign(payload.begin(), payload.begin() + static_cast<std::ptrdiff_t>(half));
            record.after.assign(payload.begin() + static_cast<std::ptrdiff_t>(half), payload.end());
        }
        records.push_back(std::move(record));
    }

    return records;
}

}  // namespace minidb
