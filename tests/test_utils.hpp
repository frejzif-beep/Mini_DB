// ============================================================================
//  MiniDB — вспомогательные средства тестов
//
//  TempFile создаёт уникальное имя во временном каталоге, удаляет старый
//  файл перед тестом и убирает новый после. Нужен для тестов хранилища,
//  которые работают с настоящим файлом *.mdb.
// ============================================================================

#pragma once

#include <filesystem>
#include <string>
#include <system_error>
#include <utility>

namespace minidb::test {

/// Временный файл БД, удаляемый в деструкторе.
class TempFile {
public:
    /// Подготовить путь `name` во временном каталоге.
    explicit TempFile(std::string name)
        : path_(std::filesystem::temp_directory_path() / name),
          path_string_(path_.string()) {
        std::error_code error;
        std::filesystem::remove(path_, error);
    }

    /// Удалить файл, если он остался.
    ~TempFile() {
        std::error_code error;
        std::filesystem::remove(path_, error);
    }

    TempFile(const TempFile&) = delete;
    TempFile& operator=(const TempFile&) = delete;

    /// Путь к файлу в виде строки.
    [[nodiscard]] const std::string& path() const noexcept { return path_string_; }

private:
    std::filesystem::path path_;
    std::string path_string_;
};

}  // namespace minidb::test
