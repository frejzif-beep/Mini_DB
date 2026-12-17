// ============================================================================
//  Тесты: лексический анализатор SQL
//
//  Проверяют ключевые слова без учёта регистра и понятные ошибки с подсветкой.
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
