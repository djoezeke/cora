#include <Cora/Lexer/TokenList.h>
#include <catch2/catch_test_macros.hpp>

TEST_CASE("TokenList stores tag and location in independent columns",
          "[lexer][token-list]")
{
    cora::lexer::TokenList<> tokens;
    tokens.allocate(cora::Token::Tag::T_IDENT, 3, 8);
    tokens.allocate(cora::Token::Tag::T_EOF, 8, 8);

    REQUIRE(tokens.size() == 2);
    REQUIRE(tokens.items<cora::lexer::TokenList<>::Field::tag>().size() == 2);
    REQUIRE(tokens.items<cora::lexer::TokenList<>::Field::loc>().size() == 2);
    REQUIRE(tokens.tag(0) == cora::Token::Tag::T_IDENT);
    REQUIRE(tokens.start(0) == 3);
    REQUIRE(tokens.end(0) == 8);
    REQUIRE(tokens.token(1).tag == cora::Token::Tag::T_EOF);

    tokens.truncate(1);
    REQUIRE(tokens.size() == 1);
    REQUIRE(tokens.tag(0) == cora::Token::Tag::T_IDENT);
}
