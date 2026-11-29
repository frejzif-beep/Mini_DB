// ============================================================================
//  Тесты: лексический анализатор SQL
//
//  Проверяют ключевые слова без учёта регистра, идентификаторы, целые и
//  дробные числа, строки с удвоением кавычки, все операторы и пунктуацию,
//  комментарии `--`, позиции токенов и понятные ошибки с подсветкой.
// ============================================================================

#include "framework.hpp"

#include "minidb/sql/lexer.hpp"
#include "minidb/sql/token.hpp"

#include <string>
#include <string_view>
#include <vector>

using minidb::StatusCode;
using minidb::sql::Lexer;
using minidb::sql::Token;
using minidb::sql::TokenType;
using minidb::sql::describe_token;
using minidb::sql::token_type_name;

namespace {

/// Разобрать весь текст и вернуть токены (включая End).
std::vector<Token> lex(std::string_view source) {
    Lexer lexer(source);
    auto result = lexer.tokenize_all();
    if (!result.ok()) {
        ::minidb::test::fail("не удалось разобрать: " + result.status().to_string(), __FILE__,
                             __LINE__);
    }
    return std::move(result).value();
}

}  // namespace

/// Пустой ввод — единственный токен End в позиции (1,1).
MINIDB_TEST(lexer, empty_input_has_end) {
    const auto tokens = lex("");
    CHECK_EQ(tokens.size(), std::size_t{1});
    CHECK_EQ(tokens[0].type, TokenType::End);
    CHECK_EQ(tokens[0].pos.line, 1);
    CHECK_EQ(tokens[0].pos.column, 1);
}

/// Ключевые слова распознаются без учёта регистра и нормализуются в верхний.
MINIDB_TEST(lexer, keywords_case_insensitive) {
    const auto tokens = lex("SeLeCt FROM where");
    CHECK_EQ(tokens[0].type, TokenType::Select);
    CHECK_EQ(tokens[1].type, TokenType::From);
    CHECK_EQ(tokens[2].type, TokenType::Where);
    CHECK_EQ(tokens[0].text, std::string{"SELECT"});
    CHECK_EQ(tokens[1].text, std::string{"FROM"});
    CHECK_EQ(tokens[2].text, std::string{"WHERE"});
}

/// Идентификаторы сохраняют исходный регистр.
MINIDB_TEST(lexer, identifiers_keep_case) {
    const auto tokens = lex("Users userName _tmp x1");
    CHECK_EQ(tokens[0].type, TokenType::Identifier);
    CHECK_EQ(tokens[0].text, std::string{"Users"});
    CHECK_EQ(tokens[1].text, std::string{"userName"});
    CHECK_EQ(tokens[2].text, std::string{"_tmp"});
    CHECK_EQ(tokens[3].text, std::string{"x1"});
}

/// Целые и дробные числа, включая экспоненциальную запись.
MINIDB_TEST(lexer, integer_and_float_numbers) {
    const auto tokens = lex("42 3.14 2e3 1.5E-2");
    CHECK_EQ(tokens[0].type, TokenType::Integer);
    CHECK_EQ(tokens[0].text, std::string{"42"});
    CHECK_EQ(tokens[1].type, TokenType::Float);
    CHECK_EQ(tokens[1].text, std::string{"3.14"});
    CHECK_EQ(tokens[2].type, TokenType::Float);
    CHECK_EQ(tokens[2].text, std::string{"2e3"});
    CHECK_EQ(tokens[3].type, TokenType::Float);
    CHECK_EQ(tokens[3].text, std::string{"1.5E-2"});
}

/// Число не склеивается с точкой, если после неё нет цифры.
MINIDB_TEST(lexer, dot_without_fraction_is_separate) {
    const auto tokens = lex("1.foo");
    CHECK_EQ(tokens[0].type, TokenType::Integer);
    CHECK_EQ(tokens[1].type, TokenType::Dot);
    CHECK_EQ(tokens[2].type, TokenType::Identifier);
}

/// Позиция токена: смещение, строка и колонка.
MINIDB_TEST(lexer, token_positions) {
    const auto tokens = lex("SELECT 42");
    CHECK_EQ(tokens[1].pos.offset, std::size_t{7});
    CHECK_EQ(tokens[1].pos.line, 1);
    CHECK_EQ(tokens[1].pos.column, 8);
}

/// Позиция на второй строке.
MINIDB_TEST(lexer, positions_on_second_line) {
    const auto tokens = lex("SELECT\n  id");
    CHECK_EQ(tokens[1].type, TokenType::Identifier);
    CHECK_EQ(tokens[1].pos.offset, std::size_t{9});
    CHECK_EQ(tokens[1].pos.line, 2);
    CHECK_EQ(tokens[1].pos.column, 3);
}

/// Простая строка в одинарных кавычках.
MINIDB_TEST(lexer, simple_string) {
    const auto tokens = lex("'привет'");
    CHECK_EQ(tokens[0].type, TokenType::String);
    CHECK_EQ(tokens[0].text, std::string{"привет"});
}

/// Удвоенная кавычка внутри строки превращается в одну.
MINIDB_TEST(lexer, string_with_escaped_quote) {
    const auto tokens = lex("'it''s'");
    CHECK_EQ(tokens[0].type, TokenType::String);
    CHECK_EQ(tokens[0].text, std::string{"it's"});
}

/// Строка может содержать перевод строки.
MINIDB_TEST(lexer, multiline_string) {
    const auto tokens = lex("SELECT 'a\nb'");
    CHECK_EQ(tokens[1].type, TokenType::String);
    CHECK_EQ(tokens[1].text, std::string{"a\nb"});
}

/// Все операторы сравнения и арифметики.
MINIDB_TEST(lexer, operators) {
    const auto tokens = lex("+ - * / % = <> != < <= > >=");
    CHECK_EQ(tokens[0].type, TokenType::Plus);
    CHECK_EQ(tokens[1].type, TokenType::Minus);
    CHECK_EQ(tokens[2].type, TokenType::Star);
    CHECK_EQ(tokens[3].type, TokenType::Slash);
    CHECK_EQ(tokens[4].type, TokenType::Percent);
    CHECK_EQ(tokens[5].type, TokenType::Eq);
    CHECK_EQ(tokens[6].type, TokenType::NotEq);
    CHECK_EQ(tokens[7].type, TokenType::NotEq);
    CHECK_EQ(tokens[8].type, TokenType::Lt);
    CHECK_EQ(tokens[9].type, TokenType::LtEq);
    CHECK_EQ(tokens[10].type, TokenType::Gt);
    CHECK_EQ(tokens[11].type, TokenType::GtEq);
}

/// Пунктуация.
MINIDB_TEST(lexer, punctuation) {
    const auto tokens = lex(", ; ( ) .");
    CHECK_EQ(tokens[0].type, TokenType::Comma);
    CHECK_EQ(tokens[1].type, TokenType::Semicolon);
    CHECK_EQ(tokens[2].type, TokenType::LParen);
    CHECK_EQ(tokens[3].type, TokenType::RParen);
    CHECK_EQ(tokens[4].type, TokenType::Dot);
}

/// Комментарий `--` пропускается до конца строки.
MINIDB_TEST(lexer, line_comment_is_skipped) {
    const auto tokens = lex("SELECT -- это комментарий\n 1");
    CHECK_EQ(tokens[0].type, TokenType::Select);
    CHECK_EQ(tokens[1].type, TokenType::Integer);
    CHECK_EQ(tokens[1].text, std::string{"1"});
}

/// Комментарий в конце ввода не мешает завершающему токену.
MINIDB_TEST(lexer, comment_at_end) {
    const auto tokens = lex("SELECT 1 -- хвост");
    CHECK_EQ(tokens.size(), std::size_t{3});
    CHECK_EQ(tokens[2].type, TokenType::End);
}

/// Псевдонимы типов распознаются как типы.
MINIDB_TEST(lexer, type_aliases) {
    const auto tokens = lex("INTEGER BOOLEAN REAL");
    CHECK_EQ(tokens[0].type, TokenType::TypeInt);
    CHECK_EQ(tokens[1].type, TokenType::TypeBool);
    CHECK_EQ(tokens[2].type, TokenType::TypeDouble);
}

/// Минус перед числом — отдельный токен.
MINIDB_TEST(lexer, minus_is_separate_token) {
    const auto tokens = lex("-5");
    CHECK_EQ(tokens[0].type, TokenType::Minus);
    CHECK_EQ(tokens[1].type, TokenType::Integer);
}

/// Незавершённая строка: код ошибки, пояснение и подсветка.
MINIDB_TEST(lexer, unterminated_string_error) {
    Lexer lexer("SELECT 'abc");
    auto result = lexer.tokenize_all();
    CHECK_FALSE(result.ok());
    CHECK_EQ(result.status().code(), StatusCode::ParseError);
    const auto message = result.status().message();
    CHECK(message.find("незавершённая") != std::string_view::npos);
    CHECK(message.find("строка 1") != std::string_view::npos);
    CHECK(message.find("^") != std::string_view::npos);
}

/// Неизвестный символ: код ошибки, позиция и сам символ.
MINIDB_TEST(lexer, unexpected_character_error) {
    Lexer lexer("SELECT #");
    auto result = lexer.tokenize_all();
    CHECK_FALSE(result.ok());
    const auto message = result.status().message();
    CHECK(message.find("неожиданный символ '#'") != std::string_view::npos);
    CHECK(message.find("позиция 8") != std::string_view::npos);
}

/// Одиночный `!` — ошибка с подсказкой про `!=`.
MINIDB_TEST(lexer, lone_bang_error) {
    Lexer lexer("!");
    auto result = lexer.tokenize_all();
    CHECK_FALSE(result.ok());
    CHECK(result.status().message().find("ожидалось '!='") != std::string_view::npos);
}

/// Имена видов токенов.
MINIDB_TEST(lexer, token_type_names) {
    CHECK_EQ(token_type_name(TokenType::Select), std::string_view{"Select"});
    CHECK_EQ(token_type_name(TokenType::Identifier), std::string_view{"Identifier"});
    CHECK_EQ(token_type_name(TokenType::End), std::string_view{"End"});
    CHECK_EQ(token_type_name(TokenType::TypeVarchar), std::string_view{"TypeVarchar"});
}

/// Понятные описания токенов для сообщений об ошибках.
MINIDB_TEST(lexer, describe_tokens) {
    const auto tokens = lex("SELECT , 'x' 42");
    CHECK_EQ(describe_token(tokens[0]), std::string{"ключевое слово SELECT"});
    CHECK_EQ(describe_token(tokens[1]), std::string{"','"});
    CHECK_EQ(describe_token(tokens[2]), std::string{"строка 'x'"});
    CHECK_EQ(describe_token(tokens[3]), std::string{"число 42"});
    CHECK_EQ(describe_token(tokens[4]), std::string{"конец запроса"});
}
