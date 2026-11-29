// MiniDB — реализация парсера SQL
//
//  Рекурсивный спуск по токенам: инструкции CREATE TABLE / INSERT / SELECT,
//  список колонок и ограничений, значения INSERT, выражения с приоритетами.
//  Все ошибки формируются через format_sql_error: код, строка, позиция и `^`.

#include "minidb/sql/parser.hpp"

#include <charconv>
#include <cstdint>
#include <format>
#include <limits>
#include <optional>
#include <utility>

namespace minidb::sql {

/// Создать парсер и сразу выполнить лексический анализ.
Parser::Parser(std::string_view source) : source_(source) {
    Lexer lexer(source);
    auto tokens = lexer.tokenize_all();
    if (!tokens.ok()) {
        lex_status_ = tokens.status();
        tokens_.push_back(Token{TokenType::End, "", Position{source.size(), 1, 1}});
        return;
    }
    tokens_ = std::move(tokens).value();
}

/// Разобрать ровно одну инструкцию.
Result<StatementPtr> Parser::parse(std::string_view source) {
    Parser parser(source);
    if (!parser.lex_status_.ok()) {
        return parser.lex_status_;
    }
    auto statement = parser.parse_statement();
    if (!statement.ok()) {
        return statement.status();
    }
    if (!parser.check(TokenType::End)) {
        return parser.unexpected(parser.peek(), "конец запроса");
    }
    return statement;
}

/// Разобрать скрипт из нескольких инструкций.
Result<std::vector<StatementPtr>> Parser::parse_script(std::string_view source) {
    Parser parser(source);
    if (!parser.lex_status_.ok()) {
        return parser.lex_status_;
    }

    std::vector<StatementPtr> statements;
    while (!parser.check(TokenType::End)) {
        auto statement = parser.parse_statement();
        if (!statement.ok()) {
            return statement.status();
        }
        statements.push_back(std::move(statement).value());
    }
    return statements;
}

/// Разобрать одну инструкцию.
Result<StatementPtr> Parser::parse_statement() {
    const Token& first = peek();
    if (first.type == TokenType::End) {
        return error_at(first,
                        "пустой запрос: ожидалось CREATE, DROP, DESCRIBE, INSERT или SELECT");
    }

    if (match(TokenType::Create)) {
        auto result = parse_create_table();
        if (!result.ok()) {
            return result.status();
        }
        result.value()->pos = first.pos;
        return result;
    }
    if (match(TokenType::Drop)) {
        auto result = parse_drop_table();
        if (!result.ok()) {
            return result.status();
        }
        result.value()->pos = first.pos;
        return result;
    }
    if (match(TokenType::Describe) || match(TokenType::Desc)) {
        auto result = parse_describe();
        if (!result.ok()) {
            return result.status();
        }
        result.value()->pos = first.pos;
        return result;
    }
    if (match(TokenType::Insert)) {
        auto result = parse_insert();
        if (!result.ok()) {
            return result.status();
        }
        result.value()->pos = first.pos;
        return result;
    }
    if (match(TokenType::Select)) {
        auto result = parse_select();
        if (!result.ok()) {
            return result.status();
        }
        result.value()->pos = first.pos;
        return result;
    }

    return unexpected(first, "CREATE, DROP, DESCRIBE, INSERT или SELECT");
}

/// Разобрать CREATE TABLE.
Result<StatementPtr> Parser::parse_create_table() {
    auto table_token = expect(TokenType::Table, "TABLE");
    if (!table_token.ok()) {
        return table_token.status();
    }

    auto name_token = expect(TokenType::Identifier, "имя таблицы");
    if (!name_token.ok()) {
        return name_token.status();
    }

    auto open = expect(TokenType::LParen, "'(' после имени таблицы");
    if (!open.ok()) {
        return open.status();
    }

    auto statement = std::make_unique<CreateTableStmt>();
    statement->table = name_token.value()->text;

    std::optional<std::string> table_primary_key;
    Position table_primary_key_pos;

    if (check(TokenType::RParen)) {
        return error_at(peek(), "таблица должна содержать хотя бы одну колонку");
    }

    while (true) {
        if (check(TokenType::Primary)) {
            // Ограничение уровня таблицы: PRIMARY KEY (col).
            const Position pos = peek().pos;
            advance();
            auto key = expect(TokenType::Key, "KEY");
            if (!key.ok()) {
                return key.status();
            }
            auto pk_open = expect(TokenType::LParen, "'(' в PRIMARY KEY");
            if (!pk_open.ok()) {
                return pk_open.status();
            }
            auto pk_column = expect(TokenType::Identifier, "имя колонки в PRIMARY KEY");
            if (!pk_column.ok()) {
                return pk_column.status();
            }
            auto pk_close = expect(TokenType::RParen, "')' в PRIMARY KEY");
            if (!pk_close.ok()) {
                return pk_close.status();
            }
            if (table_primary_key.has_value()) {
                return error_at(peek(), "PRIMARY KEY можно указать только один раз");
            }
            table_primary_key = pk_column.value()->text;
            table_primary_key_pos = pos;
        } else {
            auto column = parse_column_definition();
            if (!column.ok()) {
                return column.status();
            }
            statement->columns.push_back(std::move(column).value());
        }

        if (!match(TokenType::Comma)) {
            break;
        }
    }

    auto close = expect(TokenType::RParen, "')' в конце описания таблицы");
    if (!close.ok()) {
        return close.status();
    }
    auto semicolon = expect(TokenType::Semicolon, "';' в конце запроса");
    if (!semicolon.ok()) {
        return semicolon.status();
    }

    if (statement->columns.empty()) {
        return error_at(*close.value(), "таблица должна содержать хотя бы одну колонку");
    }

    if (table_primary_key.has_value()) {
        bool found = false;
        for (ColumnDef& column : statement->columns) {
            if (column.name == *table_primary_key) {
                column.primary_key = true;
                column.not_null = true;
                found = true;
                break;
            }
        }
        if (!found) {
            return Status::error(
                StatusCode::ParseError,
                format_sql_error(source_, table_primary_key_pos,
                                 std::format("колонка \"{}\" из PRIMARY KEY не найдена",
                                             *table_primary_key)));
        }
    }

    return StatementPtr(std::move(statement));
}

/// Разобрать DROP TABLE.
Result<StatementPtr> Parser::parse_drop_table() {
    auto table_token = expect(TokenType::Table, "TABLE после DROP");
    if (!table_token.ok()) {
        return table_token.status();
    }
    auto name_token = expect(TokenType::Identifier, "имя таблицы");
    if (!name_token.ok()) {
        return name_token.status();
    }
    auto semicolon = expect(TokenType::Semicolon, "';' в конце запроса");
    if (!semicolon.ok()) {
        return semicolon.status();
    }

    auto statement = std::make_unique<DropTableStmt>();
    statement->table = name_token.value()->text;
    return StatementPtr(std::move(statement));
}

/// Разобрать DESCRIBE / DESC.
Result<StatementPtr> Parser::parse_describe() {
    auto name_token = expect(TokenType::Identifier, "имя таблицы после DESCRIBE");
    if (!name_token.ok()) {
        return name_token.status();
    }
    auto semicolon = expect(TokenType::Semicolon, "';' в конце запроса");
    if (!semicolon.ok()) {
        return semicolon.status();
    }

    auto statement = std::make_unique<DescribeStmt>();
    statement->table = name_token.value()->text;
    return StatementPtr(std::move(statement));
}

/// Разобрать одну колонку: имя, тип и ограничения.
Result<ColumnDef> Parser::parse_column_definition() {
    auto name_token = expect(TokenType::Identifier, "имя колонки");
    if (!name_token.ok()) {
        return name_token.status();
    }

    ColumnDef column;
    column.name = name_token.value()->text;
    column.pos = name_token.value()->pos;

    const Token& type_token = peek();
    switch (type_token.type) {
        case TokenType::TypeInt:
            column.type = TypeId::Int;
            advance();
            break;
        case TokenType::TypeBigInt:
            column.type = TypeId::BigInt;
            advance();
            break;
        case TokenType::TypeDouble:
            column.type = TypeId::Double;
            advance();
            break;
        case TokenType::TypeBool:
            column.type = TypeId::Bool;
            advance();
            break;
        case TokenType::TypeVarchar: {
            column.type = TypeId::Varchar;
            advance();
            auto open = expect(TokenType::LParen, "'(' после VARCHAR");
            if (!open.ok()) {
                return open.status();
            }
            auto length_token = expect(TokenType::Integer, "длина VARCHAR(n)");
            if (!length_token.ok()) {
                return length_token.status();
            }
            std::int64_t length = 0;
            const std::string& text = length_token.value()->text;
            const auto parsed = std::from_chars(text.data(), text.data() + text.size(), length);
            if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size() ||
                length <= 0 || length > 65535) {
                return error_at(*length_token.value(),
                                "длина VARCHAR должна быть целым числом от 1 до 65535");
            }
            column.varchar_length = static_cast<std::size_t>(length);
            auto close = expect(TokenType::RParen, "')' после длины VARCHAR");
            if (!close.ok()) {
                return close.status();
            }
            break;
        }
        default:
            return unexpected(type_token, "тип данных (INT, BIGINT, DOUBLE, BOOL, VARCHAR)");
    }

    while (true) {
        if (match(TokenType::Not)) {
            auto null_token = expect(TokenType::Null, "NULL после NOT");
            if (!null_token.ok()) {
                return null_token.status();
            }
            column.not_null = true;
            continue;
        }
        if (match(TokenType::Primary)) {
            auto key_token = expect(TokenType::Key, "KEY после PRIMARY");
            if (!key_token.ok()) {
                return key_token.status();
            }
            column.primary_key = true;
            column.not_null = true;
            continue;
        }
        if (match(TokenType::Unique)) {
            column.unique = true;
            continue;
        }
        if (match(TokenType::Default)) {
            auto value = parse_additive();
            if (!value.ok()) {
                return value.status();
            }
            column.has_default = true;
            column.default_value = std::move(value).value();
            continue;
        }
        break;
    }

    return column;
}

/// Разобрать INSERT.
Result<StatementPtr> Parser::parse_insert() {
    auto into = expect(TokenType::Into, "INTO после INSERT");
    if (!into.ok()) {
        return into.status();
    }
    auto table_token = expect(TokenType::Identifier, "имя таблицы");
    if (!table_token.ok()) {
        return table_token.status();
    }

    auto statement = std::make_unique<InsertStmt>();
    statement->table = table_token.value()->text;

    if (match(TokenType::LParen)) {
        while (true) {
            auto column = expect(TokenType::Identifier, "имя колонки");
            if (!column.ok()) {
                return column.status();
            }
            statement->columns.push_back(column.value()->text);
            if (!match(TokenType::Comma)) {
                break;
            }
        }
        auto close = expect(TokenType::RParen, "')' после списка колонок");
        if (!close.ok()) {
            return close.status();
        }
    }

    auto values = expect(TokenType::Values, "VALUES после имени таблицы");
    if (!values.ok()) {
        return values.status();
    }

    while (true) {
        auto open = expect(TokenType::LParen, "'(' перед значениями строки");
        if (!open.ok()) {
            return open.status();
        }

        std::vector<ExprPtr> row;
        if (!check(TokenType::RParen)) {
            while (true) {
                auto value = parse_expression();
                if (!value.ok()) {
                    return value.status();
                }
                row.push_back(std::move(value).value());
                if (!match(TokenType::Comma)) {
                    break;
                }
            }
        }
        statement->rows.push_back(std::move(row));

        auto close = expect(TokenType::RParen, "')' после значений строки");
        if (!close.ok()) {
            return close.status();
        }

        if (!match(TokenType::Comma)) {
            break;
        }
    }

    auto semicolon = expect(TokenType::Semicolon, "';' в конце запроса");
    if (!semicolon.ok()) {
        return semicolon.status();
    }
    return StatementPtr(std::move(statement));
}

/// Разобрать SELECT (базовый: список выражений, FROM, WHERE).
Result<StatementPtr> Parser::parse_select() {
    auto statement = std::make_unique<SelectStmt>();
    if (match(TokenType::Distinct)) {
        statement->distinct = true;
    } else {
        match(TokenType::All);
    }

    while (true) {
        auto item = parse_select_item();
        if (!item.ok()) {
            return item.status();
        }
        statement->items.push_back(std::move(item).value());
        if (!match(TokenType::Comma)) {
            break;
        }
    }

    if (match(TokenType::From)) {
        statement->has_from = true;
        auto table_token = expect(TokenType::Identifier, "имя таблицы после FROM");
        if (!table_token.ok()) {
            return table_token.status();
        }
        statement->from_table = table_token.value()->text;
        if (check(TokenType::Identifier)) {
            statement->from_alias = advance().text;
        }
    }

    if (match(TokenType::Where)) {
        auto where = parse_expression();
        if (!where.ok()) {
            return where.status();
        }
        statement->where = std::move(where).value();
    }

    auto semicolon = expect(TokenType::Semicolon, "';' в конце запроса");
    if (!semicolon.ok()) {
        return semicolon.status();
    }
    return StatementPtr(std::move(statement));
}

/// Разобрать элемент списка SELECT.
Result<SelectItem> Parser::parse_select_item() {
    SelectItem item;
    item.pos = peek().pos;

    if (match(TokenType::Star)) {
        item.star = true;
        return item;
    }

    auto expression = parse_expression();
    if (!expression.ok()) {
        return expression.status();
    }
    item.expr = std::move(expression).value();

    if (match(TokenType::As)) {
        auto alias = expect(TokenType::Identifier, "псевдоним после AS");
        if (!alias.ok()) {
            return alias.status();
        }
        item.alias = alias.value()->text;
    } else if (check(TokenType::Identifier)) {
        item.alias = advance().text;
    }

    return item;
}

/// Разобрать выражение целиком.
Result<ExprPtr> Parser::parse_expression() {
    return parse_or();
}

/// OR (самый низкий приоритет).
Result<ExprPtr> Parser::parse_or() {
    auto left = parse_and();
    if (!left.ok()) {
        return left.status();
    }

    while (match(TokenType::Or)) {
        auto right = parse_and();
        if (!right.ok()) {
            return right.status();
        }
        const Position pos = left.value()->pos;
        left = ExprPtr(std::make_unique<BinaryExpr>(BinaryExpr::Op::Or, std::move(left).value(),
                                                    std::move(right).value(), pos));
    }
    return std::move(left).value();
}

/// AND.
Result<ExprPtr> Parser::parse_and() {
    auto left = parse_not();
    if (!left.ok()) {
        return left.status();
    }

    while (match(TokenType::And)) {
        auto right = parse_not();
        if (!right.ok()) {
            return right.status();
        }
        const Position pos = left.value()->pos;
        left = ExprPtr(std::make_unique<BinaryExpr>(BinaryExpr::Op::And, std::move(left).value(),
                                                    std::move(right).value(), pos));
    }
    return std::move(left).value();
}

/// NOT.
Result<ExprPtr> Parser::parse_not() {
    if (check(TokenType::Not)) {
        const Position pos = peek().pos;
        advance();
        auto operand = parse_not();
        if (!operand.ok()) {
            return operand.status();
        }
        return ExprPtr(std::make_unique<UnaryExpr>(UnaryExpr::Op::Not,
                                                   std::move(operand).value(), pos));
    }
    return parse_comparison();
}

/// Сравнения, IS [NOT] NULL, [NOT] LIKE.
Result<ExprPtr> Parser::parse_comparison() {
    auto left = parse_additive();
    if (!left.ok()) {
        return left.status();
    }

    while (true) {
        BinaryExpr::Op op;
        if (match(TokenType::Eq)) {
            op = BinaryExpr::Op::Eq;
        } else if (match(TokenType::NotEq)) {
            op = BinaryExpr::Op::NotEq;
        } else if (match(TokenType::LtEq)) {
            op = BinaryExpr::Op::LtEq;
        } else if (match(TokenType::Lt)) {
            op = BinaryExpr::Op::Lt;
        } else if (match(TokenType::GtEq)) {
            op = BinaryExpr::Op::GtEq;
        } else if (match(TokenType::Gt)) {
            op = BinaryExpr::Op::Gt;
        } else {
            break;
        }

        auto right = parse_additive();
        if (!right.ok()) {
            return right.status();
        }
        const Position pos = left.value()->pos;
        left = ExprPtr(std::make_unique<BinaryExpr>(op, std::move(left).value(),
                                                    std::move(right).value(), pos));
    }

    if (match(TokenType::Is)) {
        const bool negated = match(TokenType::Not);
        auto null_token = expect(TokenType::Null, "NULL после IS");
        if (!null_token.ok()) {
            return null_token.status();
        }
        const Position pos = left.value()->pos;
        return ExprPtr(std::make_unique<IsNullExpr>(std::move(left).value(), negated, pos));
    }

    if (match(TokenType::Not)) {
        if (!match(TokenType::Like)) {
            return error_at(peek(), "после NOT ожидалось LIKE");
        }
        auto right = parse_additive();
        if (!right.ok()) {
            return right.status();
        }
        const Position pos = left.value()->pos;
        return ExprPtr(std::make_unique<BinaryExpr>(BinaryExpr::Op::Like, std::move(left).value(),
                                                    std::move(right).value(), pos));
    }

    if (match(TokenType::Like)) {
        auto right = parse_additive();
        if (!right.ok()) {
            return right.status();
        }
        const Position pos = left.value()->pos;
        return ExprPtr(std::make_unique<BinaryExpr>(BinaryExpr::Op::Like, std::move(left).value(),
                                                    std::move(right).value(), pos));
    }

    return std::move(left).value();
}

/// Сложение и вычитание.
Result<ExprPtr> Parser::parse_additive() {
    auto left = parse_multiplicative();
    if (!left.ok()) {
        return left.status();
    }

    while (true) {
        BinaryExpr::Op op;
        if (match(TokenType::Plus)) {
            op = BinaryExpr::Op::Add;
        } else if (match(TokenType::Minus)) {
            op = BinaryExpr::Op::Sub;
        } else {
            break;
        }
        auto right = parse_multiplicative();
        if (!right.ok()) {
            return right.status();
        }
        const Position pos = left.value()->pos;
        left = ExprPtr(std::make_unique<BinaryExpr>(op, std::move(left).value(),
                                                    std::move(right).value(), pos));
    }
    return std::move(left).value();
}

/// Умножение, деление и остаток.
Result<ExprPtr> Parser::parse_multiplicative() {
    auto left = parse_unary();
    if (!left.ok()) {
        return left.status();
    }

    while (true) {
        BinaryExpr::Op op;
        if (match(TokenType::Star)) {
            op = BinaryExpr::Op::Mul;
        } else if (match(TokenType::Slash)) {
            op = BinaryExpr::Op::Div;
        } else if (match(TokenType::Percent)) {
            op = BinaryExpr::Op::Mod;
        } else {
            break;
        }
        auto right = parse_unary();
        if (!right.ok()) {
            return right.status();
        }
        const Position pos = left.value()->pos;
        left = ExprPtr(std::make_unique<BinaryExpr>(op, std::move(left).value(),
                                                    std::move(right).value(), pos));
    }
    return std::move(left).value();
}

/// Унарные плюс и минус.
Result<ExprPtr> Parser::parse_unary() {
    if (check(TokenType::Plus) || check(TokenType::Minus)) {
        const Position pos = peek().pos;
        const bool is_minus = check(TokenType::Minus);
        advance();
        auto operand = parse_unary();
        if (!operand.ok()) {
            return operand.status();
        }
        return ExprPtr(std::make_unique<UnaryExpr>(
            is_minus ? UnaryExpr::Op::Minus : UnaryExpr::Op::Plus, std::move(operand).value(), pos));
    }
    return parse_primary();
}

/// Первичное выражение: литерал, колонка, вызов функции, скобки.
Result<ExprPtr> Parser::parse_primary() {
    const Token& token = peek();

    switch (token.type) {
        case TokenType::Integer: {
            advance();
            std::int64_t number = 0;
            const std::string& text = token.text;
            const auto parsed = std::from_chars(text.data(), text.data() + text.size(), number);
            if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size()) {
                return error_at(token, std::format("некорректное целое число \"{}\"", text));
            }
            if (number >= std::numeric_limits<std::int32_t>::min() &&
                number <= std::numeric_limits<std::int32_t>::max()) {
                return ExprPtr(std::make_unique<LiteralExpr>(
                    Value::make_int(static_cast<std::int32_t>(number)), token.pos));
            }
            return ExprPtr(std::make_unique<LiteralExpr>(Value::make_bigint(number), token.pos));
        }
        case TokenType::Float: {
            advance();
            double number = 0.0;
            const std::string& text = token.text;
            const auto parsed = std::from_chars(text.data(), text.data() + text.size(), number);
            if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size()) {
                return error_at(token, std::format("некорректное дробное число \"{}\"", text));
            }
            return ExprPtr(
                std::make_unique<LiteralExpr>(Value::make_double(number), token.pos));
        }
        case TokenType::String:
            advance();
            return ExprPtr(
                std::make_unique<LiteralExpr>(Value::make_varchar(token.text), token.pos));
        case TokenType::True:
            advance();
            return ExprPtr(std::make_unique<LiteralExpr>(Value::make_bool(true), token.pos));
        case TokenType::False:
            advance();
            return ExprPtr(std::make_unique<LiteralExpr>(Value::make_bool(false), token.pos));
        case TokenType::Null:
            advance();
            return ExprPtr(std::make_unique<LiteralExpr>(Value::null(), token.pos));
        case TokenType::LParen: {
            advance();
            auto expression = parse_expression();
            if (!expression.ok()) {
                return expression.status();
            }
            auto close = expect(TokenType::RParen, "')' после выражения");
            if (!close.ok()) {
                return close.status();
            }
            return expression;
        }
        case TokenType::Identifier: {
            advance();
            const std::string name = token.text;

            if (match(TokenType::Dot)) {
                auto column = expect(TokenType::Identifier, "имя колонки после точки");
                if (!column.ok()) {
                    return column.status();
                }
                return ExprPtr(std::make_unique<ColumnRefExpr>(name, column.value()->text,
                                                               token.pos));
            }

            if (match(TokenType::LParen)) {
                std::vector<ExprPtr> args;
                bool star = false;
                if (match(TokenType::Star)) {
                    star = true;
                } else if (!check(TokenType::RParen)) {
                    while (true) {
                        auto argument = parse_expression();
                        if (!argument.ok()) {
                            return argument.status();
                        }
                        args.push_back(std::move(argument).value());
                        if (!match(TokenType::Comma)) {
                            break;
                        }
                    }
                }
                auto close = expect(TokenType::RParen, "')' после аргументов функции");
                if (!close.ok()) {
                    return close.status();
                }
                return ExprPtr(std::make_unique<FunctionCallExpr>(name, std::move(args), star,
                                                                  token.pos));
            }

            return ExprPtr(std::make_unique<ColumnRefExpr>("", name, token.pos));
        }
        default:
            break;
    }

    return unexpected(token, "выражение");
}

/// Текущий токен с заглядыванием вперёд.
const Token& Parser::peek(std::size_t ahead) const {
    const std::size_t position = index_ + ahead;
    return tokens_[position < tokens_.size() ? position : tokens_.size() - 1];
}

/// Взять текущий токен и перейти к следующему.
const Token& Parser::advance() {
    const Token& token = peek();
    if (token.type != TokenType::End) {
        ++index_;
    }
    return token;
}

/// Совпадает ли текущий токен с указанным видом.
bool Parser::check(TokenType type) const {
    return peek().type == type;
}

/// Взять токен, если он нужного вида.
bool Parser::match(TokenType type) {
    if (!check(type)) {
        return false;
    }
    advance();
    return true;
}

/// Потребовать токен указанного вида.
Result<const Token*> Parser::expect(TokenType type, std::string_view expected) {
    if (!check(type)) {
        return unexpected(peek(), expected);
    }
    return &advance();
}

/// Ошибка в позиции токена.
Status Parser::error_at(const Token& token, std::string message) const {
    return Status::error(StatusCode::ParseError,
                         format_sql_error(source_, token.pos, std::move(message)));
}

/// Ошибка "ожидалось ..., получено ...".
Status Parser::unexpected(const Token& token, std::string_view expected) const {
    return error_at(token, std::format("ожидалось {}, получено {}", expected,
                                       describe_token(token)));
}

}  // namespace minidb::sql
