#include <Cora/Lexer/Lexer.h>
#include <catch2/catch_test_macros.hpp>

TEST_CASE("Lexer returns error tokens with source spans", "[lexer][errors]")
{
    constexpr std::string_view source = "name 12e+";
    const auto tokens = cora::lexer::Lexer(source).lex();

    REQUIRE(tokens.size() == 3);
    REQUIRE(tokens.tag(0) == cora::Token::Tag::T_IDENT);
    REQUIRE(tokens.tag(1) == cora::Token::Tag::T_ERR_EMPTY_EXPONENT);
    REQUIRE(tokens.tag(2) == cora::Token::Tag::T_EOF);
    REQUIRE(tokens.start(1) == 5);
    REQUIRE(tokens.end(1) == source.size());
}
