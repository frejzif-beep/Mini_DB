// MiniDB — реализация лексического анализатора SQL
//
//  Пошаговое чтение текста запроса: пробелы и комментарии пропускаются,
//  ключевые слова распознаются без учёта регистра, строки раскодируются
//  (удвоенная кавычка становится одной), числа делятся на целые и дробные.
//  При ошибке возвращается Status с позицией и подсветкой.

#include "minidb/sql/lexer.hpp"

#include <cctype>
#include <format>
#include <string>
#include <string_view>
#include <unordered_map>

namespace minidb::sql {
namespace {

/// Проверить, может ли байт начинать идентификатор.
bool is_identifier_start(char c) noexcept {
    const auto byte = static_cast<unsigned char>(c);
    return (byte >= 'a' && byte <= 'z') || (byte >= 'A' && byte <= 'Z') || byte == '_' || byte >= 0x80;
}

/// Проверить, может ли байт продолжаться в идентификаторе.
bool is_identifier_part(char c) noexcept {
    return is_identifier_start(c) || (c >= '0' && c <= '9');
}

/// Проверить, является ли символ десятичной цифрой.
bool is_digit(char c) noexcept {
    return c >= '0' && c <= '9';
}

/// Таблица ключевых слов: верхний регистр -> вид токена.
const std::unordered_map<std::string_view, TokenType>& keywords() {
    static const std::unordered_map<std::string_view, TokenType> table = {
        {"SELECT", TokenType::Select},       {"FROM", TokenType::From},
        {"WHERE", TokenType::Where},         {"AS", TokenType::As},
        {"DISTINCT", TokenType::Distinct},   {"ALL", TokenType::All},
        {"CREATE", TokenType::Create},       {"TABLE", TokenType::Table},
        {"INSERT", TokenType::Insert},       {"INTO", TokenType::Into},
        {"VALUES", TokenType::Values},       {"PRIMARY", TokenType::Primary},
        {"KEY", TokenType::Key},             {"NOT", TokenType::Not},
        {"NULL", TokenType::Null},           {"UNIQUE", TokenType::Unique},
        {"DEFAULT", TokenType::Default},     {"TRUE", TokenType::True},
        {"FALSE", TokenType::False},         {"AND", TokenType::And},
        {"OR", TokenType::Or},               {"IS", TokenType::Is},
        {"LIKE", TokenType::Like},           {"BETWEEN", TokenType::Between},
        {"IN", TokenType::In},               {"UPDATE", TokenType::Update},
        {"SET", TokenType::Set},             {"DELETE", TokenType::Delete},
        {"EXPLAIN", TokenType::Explain},     {"ORDER", TokenType::Order},
        {"BY", TokenType::By},               {"ASC", TokenType::Asc},
        {"DESC", TokenType::Desc},           {"LIMIT", TokenType::Limit},
        {"OFFSET", TokenType::Offset},       {"JOIN", TokenType::Join},
        {"ON", TokenType::On},               {"INNER", TokenType::Inner},
        {"LEFT", TokenType::Left},           {"OUTER", TokenType::Outer},
        {"GROUP", TokenType::Group},         {"HAVING", TokenType::Having},
        {"DROP", TokenType::Drop},           {"DESCRIBE", TokenType::Describe},
        {"INDEX", TokenType::Index},         {"SHOW", TokenType::Show},
        {"BEGIN", TokenType::Begin},         {"COMMIT", TokenType::Commit},
        {"ROLLBACK", TokenType::Rollback},   {"CHECKPOINT", TokenType::Checkpoint},
        {"INT", TokenType::TypeInt},         {"INTEGER", TokenType::TypeInt},
        {"BIGINT", TokenType::TypeBigInt},   {"DOUBLE", TokenType::TypeDouble},
        {"REAL", TokenType::TypeDouble},     {"BOOL", TokenType::TypeBool},
        {"BOOLEAN", TokenType::TypeBool},    {"VARCHAR", TokenType::TypeVarchar},
    };
    return table;
}

/// Привести идентификатор к верхнему регистру (только ASCII).
std::string to_upper_ascii(std::string_view text) {
    std::string result;
    result.reserve(text.size());
    for (const char c : text) {
        if (c >= 'a' && c <= 'z') {
            result += static_cast<char>(c - 'a' + 'A');
        } else {
            result += c;
        }
    }
    return result;
}

}  // namespace

/// Создать лексер над текстом запроса.
Lexer::Lexer(std::string_view source) : source_(source) {}

/// Текущий символ или '\0' за концом входа.
char Lexer::peek(std::size_t ahead) const noexcept {
    const std::size_t position = offset_ + ahead;
    return position < source_.size() ? source_[position] : '\0';
}

/// Достигнут ли конец входа.
bool Lexer::at_end() const noexcept {
    return offset_ >= source_.size();
}

/// Взять текущий символ; для UTF-8 колонка считается по видимым символам.
char Lexer::advance() noexcept {
    const char c = source_[offset_++];
    if (c == '\n') {
        ++line_;
        column_ = 1;
    } else {
        const auto byte = static_cast<unsigned char>(c);
        if ((byte & 0xC0) != 0x80) {
            ++column_;
        }
    }
    return c;
}

/// Позиция текущего символа (до его чтения).
Position Lexer::current_position() const noexcept {
    return Position{offset_, line_, column_};
}

/// Ошибка с позицией и подсветкой.
Status Lexer::error_at(Position position, std::string message) const {
    return Status::error(StatusCode::ParseError,
                         format_sql_error(source_, position, std::move(message)));
}

/// Пропустить пробелы и комментарии `--`.
void Lexer::skip_whitespace_and_comments() {
    while (!at_end()) {
        const char c = peek();
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            advance();
            continue;
        }
        if (c == '-' && peek(1) == '-') {
            while (!at_end() && peek() != '\n') {
                advance();
            }
            continue;
        }
        break;
    }
}

/// Прочитать идентификатор или ключевое слово.
Result<Token> Lexer::lex_identifier() {
    const Position start = current_position();
    const std::size_t begin = offset_;

    while (!at_end() && is_identifier_part(peek())) {
        advance();
    }

    const std::string_view original = source_.substr(begin, offset_ - begin);
    const std::string upper = to_upper_ascii(original);

    const auto it = keywords().find(upper);
    if (it != keywords().end()) {
        return Token{it->second, upper, start};
    }
    return Token{TokenType::Identifier, std::string(original), start};
}

/// Прочитать целое или дробное число.
Result<Token> Lexer::lex_number() {
    const Position start = current_position();
    const std::size_t begin = offset_;

    while (!at_end() && is_digit(peek())) {
        advance();
    }

    bool is_float = false;
    if (peek() == '.' && is_digit(peek(1))) {
        is_float = true;
        advance();
        while (!at_end() && is_digit(peek())) {
            advance();
        }
    }

    if (peek() == 'e' || peek() == 'E') {
        const char next = peek(1);
        const bool has_digit = is_digit(next) || ((next == '+' || next == '-') && is_digit(peek(2)));
        if (has_digit) {
            is_float = true;
            advance();
            if (peek() == '+' || peek() == '-') {
                advance();
            }
            while (!at_end() && is_digit(peek())) {
                advance();
            }
        }
    }

    const std::string text{source_.substr(begin, offset_ - begin)};
    return Token{is_float ? TokenType::Float : TokenType::Integer, text, start};
}

/// Прочитать строку в одинарных кавычках.
Result<Token> Lexer::lex_string() {
    const Position start = current_position();
    advance();  // открывающая кавычка

    std::string value;
    while (!at_end()) {
        const char c = advance();
        if (c == '\'') {
            if (peek() == '\'') {
                value += '\'';
                advance();
                continue;
            }
            return Token{TokenType::String, std::move(value), start};
        }
        value += c;
    }

    return error_at(start, "незавершённая строковая константа: нет закрывающей кавычки");
}

/// Получить следующий токен.
Result<Token> Lexer::next() {
    skip_whitespace_and_comments();

    const Position start = current_position();
    if (at_end()) {
        return Token{TokenType::End, "", start};
    }

    const char c = peek();
    if (is_identifier_start(c)) {
        return lex_identifier();
    }
    if (is_digit(c)) {
        return lex_number();
    }
    if (c == '\'') {
        return lex_string();
    }

    switch (c) {
        case ',':
            advance();
            return Token{TokenType::Comma, ",", start};
        case ';':
            advance();
            return Token{TokenType::Semicolon, ";", start};
        case '(':
            advance();
            return Token{TokenType::LParen, "(", start};
        case ')':
            advance();
            return Token{TokenType::RParen, ")", start};
        case '.':
            advance();
            return Token{TokenType::Dot, ".", start};
        case '*':
            advance();
            return Token{TokenType::Star, "*", start};
        case '+':
            advance();
            return Token{TokenType::Plus, "+", start};
        case '-':
            advance();
            return Token{TokenType::Minus, "-", start};
        case '/':
            advance();
            return Token{TokenType::Slash, "/", start};
        case '%':
            advance();
            return Token{TokenType::Percent, "%", start};
        case '=':
            advance();
            return Token{TokenType::Eq, "=", start};
        case '<':
            advance();
            if (peek() == '=') {
                advance();
                return Token{TokenType::LtEq, "<=", start};
            }
            if (peek() == '>') {
                advance();
                return Token{TokenType::NotEq, "<>", start};
            }
            return Token{TokenType::Lt, "<", start};
        case '>':
            advance();
            if (peek() == '=') {
                advance();
                return Token{TokenType::GtEq, ">=", start};
            }
            return Token{TokenType::Gt, ">", start};
        case '!':
            advance();
            if (peek() == '=') {
                advance();
                return Token{TokenType::NotEq, "!=", start};
            }
            return error_at(start, "неожиданный символ '!': ожидалось '!='");
        default:
            break;
    }

    return error_at(start, std::format("неожиданный символ '{}'", c));
}

/// Разобрать весь вход, включая завершающий токен End.
Result<std::vector<Token>> Lexer::tokenize_all() {
    std::vector<Token> tokens;
    while (true) {
        auto token = next();
        if (!token.ok()) {
            return token.status();
        }
        const bool is_end = token.value().type == TokenType::End;
        tokens.push_back(std::move(token).value());
        if (is_end) {
            break;
        }
    }
    return tokens;
}

}  // namespace minidb::sql
