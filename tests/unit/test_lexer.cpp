// ============================================================================
//  Тесты: лексический анализатор SQL
//
//  Проверяют ключевые слова без учёта регистра, идентификаторы, числа,
//  строки, операторы, комментарии `--` и понятные ошибки с подсветкой.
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

/// Простая строка в одинарных кавычках.
MINIDB_TEST(lexer, simple_string) {
    const auto tokens = lex("'привет'");
    CHECK_EQ(tokens[0].type, TokenType::String);
    CHECK_EQ(tokens[0].text, std::string{"привет"});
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

/// Комментарий `--` пропускается до конца строки.
MINIDB_TEST(lexer, line_comment_is_skipped) {
    const auto tokens = lex("SELECT -- это комментарий\n 1");
    CHECK_EQ(tokens[0].type, TokenType::Select);
    CHECK_EQ(tokens[1].type, TokenType::Integer);
    CHECK_EQ(tokens[1].text, std::string{"1"});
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
