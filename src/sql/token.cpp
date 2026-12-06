// MiniDB — реализация описания токенов и диагностики SQL
//
//  Имена видов токенов, понятные описания для сообщений об ошибках и
//  формирование многострочной диагностики с номером строки, позицией
//  и подсветкой `^` под ошибочным местом.

#include "minidb/sql/token.hpp"

#include <format>
#include <string>

namespace minidb::sql {

/// Английское имя вида токена (используется в тестах и отладочных сообщениях).
std::string_view token_type_name(TokenType type) noexcept {
    switch (type) {
        case TokenType::End: return "End";
        case TokenType::Identifier: return "Identifier";
        case TokenType::Integer: return "Integer";
        case TokenType::Float: return "Float";
        case TokenType::String: return "String";
        case TokenType::Select: return "Select";
        case TokenType::From: return "From";
        case TokenType::Where: return "Where";
        case TokenType::As: return "As";
        case TokenType::Distinct: return "Distinct";
        case TokenType::All: return "All";
        case TokenType::Create: return "Create";
        case TokenType::Table: return "Table";
        case TokenType::Insert: return "Insert";
        case TokenType::Into: return "Into";
        case TokenType::Values: return "Values";
        case TokenType::Primary: return "Primary";
        case TokenType::Key: return "Key";
        case TokenType::Not: return "Not";
        case TokenType::Null: return "Null";
        case TokenType::Unique: return "Unique";
        case TokenType::Default: return "Default";
        case TokenType::True: return "True";
        case TokenType::False: return "False";
        case TokenType::And: return "And";
        case TokenType::Or: return "Or";
        case TokenType::Is: return "Is";
        case TokenType::Like: return "Like";
        case TokenType::Between: return "Between";
        case TokenType::In: return "In";
        case TokenType::Update: return "Update";
        case TokenType::Set: return "Set";
        case TokenType::Delete: return "Delete";
        case TokenType::Explain: return "Explain";
        case TokenType::Order: return "Order";
        case TokenType::By: return "By";
        case TokenType::Asc: return "Asc";
        case TokenType::Desc: return "Desc";
        case TokenType::Limit: return "Limit";
        case TokenType::Offset: return "Offset";
        case TokenType::Join: return "Join";
        case TokenType::On: return "On";
        case TokenType::Inner: return "Inner";
        case TokenType::Left: return "Left";
        case TokenType::Outer: return "Outer";
        case TokenType::Group: return "Group";
        case TokenType::Having: return "Having";
        case TokenType::Drop: return "Drop";
        case TokenType::Describe: return "Describe";
        case TokenType::DescKeyword: return "DescKeyword";
        case TokenType::Index: return "Index";
        case TokenType::Show: return "Show";
        case TokenType::Begin: return "Begin";
        case TokenType::Commit: return "Commit";
        case TokenType::Rollback: return "Rollback";
        case TokenType::Checkpoint: return "Checkpoint";
        case TokenType::TypeInt: return "TypeInt";
        case TokenType::TypeBigInt: return "TypeBigInt";
        case TokenType::TypeDouble: return "TypeDouble";
        case TokenType::TypeBool: return "TypeBool";
        case TokenType::TypeVarchar: return "TypeVarchar";
        case TokenType::Comma: return "Comma";
        case TokenType::Semicolon: return "Semicolon";
        case TokenType::LParen: return "LParen";
        case TokenType::RParen: return "RParen";
        case TokenType::Dot: return "Dot";
        case TokenType::Star: return "Star";
        case TokenType::Plus: return "Plus";
        case TokenType::Minus: return "Minus";
        case TokenType::Slash: return "Slash";
        case TokenType::Percent: return "Percent";
        case TokenType::Eq: return "Eq";
        case TokenType::NotEq: return "NotEq";
        case TokenType::Lt: return "Lt";
        case TokenType::LtEq: return "LtEq";
        case TokenType::Gt: return "Gt";
        case TokenType::GtEq: return "GtEq";
    }
    return "Unknown";
}

/// Понятное пользователю описание токена для сообщений вида "получено ...".
std::string describe_token(const Token& token) {
    switch (token.type) {
        case TokenType::End: return "конец запроса";
        case TokenType::Identifier: return std::format("имя \"{}\"", token.text);
        case TokenType::Integer: return std::format("число {}", token.text);
        case TokenType::Float: return std::format("число {}", token.text);
        case TokenType::String: return std::format("строка '{}'", token.text);
        default: break;
    }

    if (token.type >= TokenType::Select && token.type <= TokenType::Show) {
        return std::format("ключевое слово {}", token.text);
    }
    if (token.type >= TokenType::TypeInt && token.type <= TokenType::TypeVarchar) {
        return std::format("тип {}", token.text);
    }

    switch (token.type) {
        case TokenType::Comma: return "','";
        case TokenType::Semicolon: return "';'";
        case TokenType::LParen: return "'('";
        case TokenType::RParen: return "')'";
        case TokenType::Dot: return "'.'";
        case TokenType::Star: return "'*'";
        case TokenType::Plus: return "'+'";
        case TokenType::Minus: return "'-'";
        case TokenType::Slash: return "'/'";
        case TokenType::Percent: return "'%'";
        case TokenType::Eq: return "'='";
        case TokenType::NotEq: return "'<>'";
        case TokenType::Lt: return "'<'";
        case TokenType::LtEq: return "'<='";
        case TokenType::Gt: return "'>'";
        case TokenType::GtEq: return "'>='";
        default: break;
    }
    return std::string{token_type_name(token.type)};
}

/// Собрать текст ошибки: строка, позиция, пояснение и строка с подсветкой.
std::string format_sql_error(std::string_view source, Position position, std::string_view message) {
    std::size_t offset = position.offset;
    if (offset > source.size()) {
        offset = source.size();
    }

    const std::size_t line_start = [&]() {
        std::size_t start = offset;
        while (start > 0 && source[start - 1] != '\n') {
            --start;
        }
        return start;
    }();

    std::size_t line_end = offset;
    while (line_end < source.size() && source[line_end] != '\n') {
        ++line_end;
    }

    // Считаем видимые символы (байты-продолжения UTF-8 не занимают знакоместа).
    std::size_t caret = 0;
    for (std::size_t i = line_start; i < offset; ++i) {
        const auto byte = static_cast<unsigned char>(source[i]);
        if ((byte & 0xC0) != 0x80) {
            ++caret;
        }
    }

    std::string line_text{source.substr(line_start, line_end - line_start)};
    std::string result = std::format("строка {}, позиция {}: {}\n", position.line, position.column,
                                     message);
    result += "  ";
    result += line_text;
    result += '\n';
    result += "  ";
    result.append(caret, ' ');
    result += "^\n";
    return result;
}

}  // namespace minidb::sql
