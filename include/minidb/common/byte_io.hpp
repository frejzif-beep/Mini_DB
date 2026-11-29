// MiniDB — чтение и запись чисел в байтовый буфер
//
//  Маленькие little-endian помощники для формата файла БД и сериализации
//  каталога. ByteWriter собирает байты в std::vector, ByteReader читает
//  их без выхода за границы и сообщает об ошибке через bool.

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace minidb {

/// Прочитать little-endian uint16.
inline std::uint16_t load_u16(const std::uint8_t* data) noexcept {
    return static_cast<std::uint16_t>(data[0]) |
           static_cast<std::uint16_t>(static_cast<std::uint16_t>(data[1]) << 8);
}

/// Прочитать little-endian uint32.
inline std::uint32_t load_u32(const std::uint8_t* data) noexcept {
    return static_cast<std::uint32_t>(data[0]) |
           (static_cast<std::uint32_t>(data[1]) << 8) |
           (static_cast<std::uint32_t>(data[2]) << 16) |
           (static_cast<std::uint32_t>(data[3]) << 24);
}

/// Прочитать little-endian uint64.
inline std::uint64_t load_u64(const std::uint8_t* data) noexcept {
    return static_cast<std::uint64_t>(load_u32(data)) |
           (static_cast<std::uint64_t>(load_u32(data + 4)) << 32);
}

/// Записать little-endian uint16.
inline void store_u16(std::uint8_t* data, std::uint16_t value) noexcept {
    data[0] = static_cast<std::uint8_t>(value & 0xFF);
    data[1] = static_cast<std::uint8_t>((value >> 8) & 0xFF);
}

/// Записать little-endian uint32.
inline void store_u32(std::uint8_t* data, std::uint32_t value) noexcept {
    data[0] = static_cast<std::uint8_t>(value & 0xFF);
    data[1] = static_cast<std::uint8_t>((value >> 8) & 0xFF);
    data[2] = static_cast<std::uint8_t>((value >> 16) & 0xFF);
    data[3] = static_cast<std::uint8_t>((value >> 24) & 0xFF);
}

/// Записать little-endian uint64.
inline void store_u64(std::uint8_t* data, std::uint64_t value) noexcept {
    store_u32(data, static_cast<std::uint32_t>(value & 0xFFFFFFFFu));
    store_u32(data + 4, static_cast<std::uint32_t>(value >> 32));
}

/// Накопитель байтов для сериализации.
class ByteWriter {
public:
    /// Добавить один байт.
    void u8(std::uint8_t value) { buffer_.push_back(value); }

    /// Добавить uint16.
    void u16(std::uint16_t value) {
        std::uint8_t bytes[2];
        store_u16(bytes, value);
        buffer_.insert(buffer_.end(), bytes, bytes + 2);
    }

    /// Добавить uint32.
    void u32(std::uint32_t value) {
        std::uint8_t bytes[4];
        store_u32(bytes, value);
        buffer_.insert(buffer_.end(), bytes, bytes + 4);
    }

    /// Добавить uint64.
    void u64(std::uint64_t value) {
        std::uint8_t bytes[8];
        store_u64(bytes, value);
        buffer_.insert(buffer_.end(), bytes, bytes + 8);
    }

    /// Добавить произвольные байты.
    void bytes(std::span<const std::uint8_t> data) {
        buffer_.insert(buffer_.end(), data.begin(), data.end());
    }

    /// Добавить строку с 16-битной длиной.
    void string16(std::string_view text) {
        u16(static_cast<std::uint16_t>(text.size()));
        buffer_.insert(buffer_.end(), text.begin(), text.end());
    }

    /// Добавить строку с 32-битной длиной.
    void string32(std::string_view text) {
        u32(static_cast<std::uint32_t>(text.size()));
        buffer_.insert(buffer_.end(), text.begin(), text.end());
    }

    /// Собранные байты.
    [[nodiscard]] const std::vector<std::uint8_t>& data() const noexcept { return buffer_; }

    /// Забрать собранные байты, очистив накопитель.
    [[nodiscard]] std::vector<std::uint8_t> take() { return std::move(buffer_); }

    /// Сколько байтов накоплено.
    [[nodiscard]] std::size_t size() const noexcept { return buffer_.size(); }

private:
    std::vector<std::uint8_t> buffer_;
};

/// Читатель байтов с проверкой границ.
class ByteReader {
public:
    /// Читать из диапазона байтов.
    explicit ByteReader(std::span<const std::uint8_t> data) : data_(data) {}

    /// Прочитать uint8.
    bool u8(std::uint8_t& value) {
        if (remaining() < 1) {
            return false;
        }
        value = data_[pos_++];
        return true;
    }

    /// Прочитать uint16.
    bool u16(std::uint16_t& value) {
        if (remaining() < 2) {
            return false;
        }
        value = load_u16(data_.data() + pos_);
        pos_ += 2;
        return true;
    }

    /// Прочитать uint32.
    bool u32(std::uint32_t& value) {
        if (remaining() < 4) {
            return false;
        }
        value = load_u32(data_.data() + pos_);
        pos_ += 4;
        return true;
    }

    /// Прочитать uint64.
    bool u64(std::uint64_t& value) {
        if (remaining() < 8) {
            return false;
        }
        value = load_u64(data_.data() + pos_);
        pos_ += 8;
        return true;
    }

    /// Прочитать строку с 16-битной длиной.
    bool string16(std::string& text) {
        std::uint16_t length = 0;
        if (!u16(length)) {
            return false;
        }
        return string_bytes(length, text);
    }

    /// Прочитать строку с 32-битной длиной.
    bool string32(std::string& text) {
        std::uint32_t length = 0;
        if (!u32(length)) {
            return false;
        }
        return string_bytes(length, text);
    }

    /// Взять следующие `length` байтов без копирования.
    bool bytes(std::size_t length, std::span<const std::uint8_t>& out) {
        if (remaining() < length) {
            return false;
        }
        out = data_.subspan(pos_, length);
        pos_ += length;
        return true;
    }

    /// Сколько байтов осталось.
    [[nodiscard]] std::size_t remaining() const noexcept { return data_.size() - pos_; }

    /// Достигнут ли конец данных.
    [[nodiscard]] bool eof() const noexcept { return pos_ >= data_.size(); }

private:
    /// Прочитать строку известной длины.
    bool string_bytes(std::size_t length, std::string& text) {
        std::span<const std::uint8_t> raw;
        if (!bytes(length, raw)) {
            return false;
        }
        text.assign(reinterpret_cast<const char*>(raw.data()), raw.size());
        return true;
    }

    std::span<const std::uint8_t> data_;
    std::size_t pos_ = 0;
};

}  // namespace minidb
