// MiniDB — токены SQL
//
//  Перечисление видов токенов (ключевые слова, идентификаторы, литералы,
//  операторы и пунктуация), позиция токена в исходном тексте и вспомогательные
//  функции: имя вида токена, описание для сообщений об ошибках и форматирование
//  диагностики с подсветкой места ошибки.

#pragma once

#include <cstddef>
#include <cstdint>
#include <ostream>
#include <string>
#include <string_view>

namespace minidb::sql {

/// Позиция в исходном тексте запроса.
///
/// `offset` — смещение от начала строки в байтах (нужно для подсветки),
/// `line` и `column` — номер строки и колонки, начиная с 1 (для пользователя).
struct Position {
    std::size_t offset = 0;
    int line = 1;
    int column = 1;
};

/// Виды лексем SQL.
enum class TokenType : std::uint8_t {
    End = 0,

    // Литералы и идентификаторы
    Identifier,  ///< имя таблицы, колонки и т. п.
    Integer,     ///< целое число: 42
    Float,       ///< дробное число: 1.5, 2e3
    String,      ///< строковая константа в одинарных кавычках

    // Ключевые слова
    Select,
    From,
    Where,
    As,
    Distinct,
    All,
    Create,
    Table,
    Insert,
    Into,
    Values,
    Primary,
    Key,
    Not,
    Null,
    Unique,
    Default,
    True,
    False,
    And,
    Or,
    Is,
    Like,
    Between,
    In,
    Update,
    Set,
    Delete,
    Explain,
    Order,
    By,
    Asc,
    Desc,
    Limit,
    Offset,
    Join,
    On,
    Inner,
    Left,
    Outer,
    Group,
    Having,
    Drop,
    Describe,
    DescKeyword,
    Index,
    Show,
    Begin,
    Commit,
    Rollback,
    Checkpoint,

    // Типы данных
    TypeInt,
    TypeBigInt,
    TypeDouble,
    TypeBool,
    TypeVarchar,

    // Пунктуация и операторы
    Comma,      ///< ,
    Semicolon,  ///< ;
    LParen,     ///< (
    RParen,     ///< )
    Dot,        ///< .
    Star,       ///< *
    Plus,       ///< +
    Minus,      ///< -
    Slash,      ///< /
    Percent,    ///< %
    Eq,         ///< =
    NotEq,      ///< <> или !=
    Lt,         ///< <
    LtEq,       ///< <=
    Gt,         ///< >
    GtEq,       ///< >=
};

/// Одна лексема: вид, исходный текст и позиция.
struct Token {
    TokenType type = TokenType::End;
    std::string text;  ///< для ключевых слов — в верхнем регистре, для строк — раскодированный текст
    Position pos;
};

/// Английское имя вида токена (для тестов и логов).
[[nodiscard]] std::string_view token_type_name(TokenType type) noexcept;

/// Печать вида токена в поток (имя вида).
inline std::ostream& operator<<(std::ostream& os, TokenType type) {
    return os << token_type_name(type);
}

/// Понятное пользователю описание токена: "ключевое слово SELECT", "';'", "число 42".
[[nodiscard]] std::string describe_token(const Token& token);

/// Собрать текст ошибки с номером строки, позицией и подсветкой `^`.
[[nodiscard]] std::string format_sql_error(std::string_view source,
                                           Position position,
                                           std::string_view message);

}  // namespace minidb::sql
