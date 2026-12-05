#include <Cora/Lexer/Token.h>
#include <Cora/Lexer/TokenNames.h>
#include <catch2/catch_test_macros.hpp>
#include <cstddef>
#include <string_view>
#include <type_traits>

TEST_CASE("Token is the compact tag and source-location value", "[lexer][token]")
{
    static_assert(std::is_trivially_copyable_v<Token>);
    static_assert(std::is_standard_layout_v<Token>);
    static_assert(offsetof(Token, tag) == 0);
    static_assert(sizeof(Token::Loc) == 2 * sizeof(std::uint32_t));
    static_assert(sizeof(Token) == 12);

    Token token{};
    token.tag = Token::Tag::T_IDENT;
    token.loc = Token::Loc{4, 9};
    REQUIRE(token.loc.start == 4);
    REQUIRE(token.loc.end == 9);
}

TEST_CASE("Token names include regular, documentation, and error tokens",
          "[lexer][token]")
{
    REQUIRE(std::string_view(token_tag_name(Token::Tag::T_EOF)) == "T_EOF");
    REQUIRE(std::string_view(token_display_name(Token::Tag::T_EOF)) ==
            "end of file");
    REQUIRE(std::string_view(token_display_name(Token::Tag::T_DOC_COMMENT)) ==
            "documentation comment");
    REQUIRE(std::string_view(
                token_display_name(Token::Tag::T_ERR_UNKNOWN_CHAR)) ==
            "unknown character");
}
