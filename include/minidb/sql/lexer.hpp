// MiniDB — лексический анализатор SQL
//
//  Превращает текст запроса в последовательность токенов. Понимает ключевые
//  слова (без учёта регистра), идентификаторы, целые и дробные числа, строки
//  в одинарных кавычках с удвоением кавычки, операторы, комментарии `--`.
//  Любая ошибка содержит позицию и подсветку места в запросе.

#pragma once

#include "minidb/common/result.hpp"
#include "minidb/sql/token.hpp"

#include <string_view>
#include <vector>

namespace minidb::sql {

/// Лексер SQL: отдаёт токены по одному или сразу весь список.
class Lexer {
public:
    /// Создать лексер над текстом запроса (текст должен жить, пока жив лексер).
    explicit Lexer(std::string_view source);

    /// Получить следующий токен. В конце входа возвращает токен End.
    [[nodiscard]] Result<Token> next();

    /// Разобрать весь вход, включая завершающий токен End.
    [[nodiscard]] Result<std::vector<Token>> tokenize_all();

private:
    /// Пропустить пробелы, переводы строк и комментарии `--`.
    void skip_whitespace_and_comments();

    /// Текущий символ или '\0', если вход закончился.
    [[nodiscard]] char peek(std::size_t ahead = 0) const noexcept;

    /// Достигнут ли конец входа.
    [[nodiscard]] bool at_end() const noexcept;

    /// Взять текущий символ и сдвинуть позицию.
    char advance() noexcept;

    /// Позиция текущего символа.
    [[nodiscard]] Position current_position() const noexcept;

    /// Сформировать ошибку с позицией и подсветкой.
    [[nodiscard]] Status error_at(Position position, std::string message) const;

    /// Прочитать идентификатор или ключевое слово.
    [[nodiscard]] Result<Token> lex_identifier();

    /// Прочитать целое или дробное число.
    [[nodiscard]] Result<Token> lex_number();

    /// Прочитать строку в одинарных кавычках.
    [[nodiscard]] Result<Token> lex_string();

    std::string_view source_;
    std::size_t offset_ = 0;
    int line_ = 1;
    int column_ = 1;
};

}  // namespace minidb::sql
