#include <Cora/Lexer/Lexer.h>
#include <Cora/Lexer/TokenNames.h>

#include <catch2/catch_test_macros.hpp>

#include <fstream>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace
{
    using Tag = cora::Token::Tag;

    std::vector<Tag> tags(const cora::lexer::TokenList<> &tokens)
    {
        std::vector<Tag> result;
        result.reserve(tokens.size());
        for (std::size_t index = 0; index < tokens.size(); ++index)
        {
            result.push_back(tokens.tag(index));
        }
        return result;
    }
} // namespace

TEST_CASE("Pull lexer recognizes keywords, literals, and punctuation",
          "[lexer]")
{
    constexpr std::string_view source =
        "pub func main() -> u32 { let n := 0x2a; return n + 1; }";
    cora::lexer::Lexer lexer(source);
    const auto tokens = lexer.lex();

    REQUIRE(tags(tokens) ==
            std::vector<Tag>{
                Tag::T_EXPORT, Tag::T_FN, Tag::T_IDENT, Tag::T_LPAREN,
                Tag::T_RPAREN, Tag::T_ARROW, Tag::T_IDENT, Tag::T_LCURLY,
                Tag::T_LET, Tag::T_IDENT, Tag::T_COLONEQ, Tag::T_INTLIT,
                Tag::T_SEMI, Tag::T_RETURN, Tag::T_IDENT, Tag::T_PLUS,
                Tag::T_INTLIT, Tag::T_SEMI, Tag::T_RCURLY, Tag::T_EOF});

    const cora::Token name = tokens.token(2);
    REQUIRE(source.substr(name.loc.start, name.loc.end - name.loc.start) ==
            "main");
}

TEST_CASE("Lexer skips trivia and emits documentation comments", "[lexer][docs]")
{
    constexpr std::string_view source =
        "// ordinary comment\n/// public function\n"
        "pub /* ordinary /* nested */ comment */ func f() {}";
    const auto tokens = cora::lexer::Lexer(source).lex();

    REQUIRE(tags(tokens) ==
            std::vector<Tag>{Tag::T_DOC_COMMENT, Tag::T_EXPORT, Tag::T_FN,
                             Tag::T_IDENT, Tag::T_LPAREN, Tag::T_RPAREN,
                             Tag::T_LCURLY, Tag::T_RCURLY, Tag::T_EOF});
    const cora::Token documentation = tokens.token(0);
    REQUIRE(source.substr(documentation.loc.start,
                          documentation.loc.end - documentation.loc.start) ==
            "/// public function");
}

TEST_CASE("Lexer returns error tokens and a terminal EOF token", "[lexer][errors]")
{
    constexpr std::string_view source = "@ \"unterminated";
    cora::lexer::Lexer lexer(source);
    const cora::Token unknown = lexer.next();
    const cora::Token string = lexer.next();
    const cora::Token eof = lexer.next();

    REQUIRE(unknown.tag == Tag::T_ERR_UNKNOWN_CHAR);
    REQUIRE(string.tag == Tag::T_ERR_UNTERMINATED_STRING);
    REQUIRE(eof.tag == Tag::T_EOF);
    REQUIRE(eof.loc.start == source.size());
    REQUIRE(lexer.next().tag == Tag::T_EOF);
}

TEST_CASE("Lexer consumes malformed literals to synchronization boundaries",
          "[lexer][errors][recovery]")
{
    constexpr std::string_view source =
        "\"bad\ttext\";\n\"missing\nlet after := 1;";
    const auto tokens = cora::lexer::Lexer(source).lex();

    REQUIRE(tokens.tag(0) == Tag::T_ERR_UNESCAPED_CONTROL_CHAR);
    REQUIRE(source.substr(tokens.start(0), tokens.end(0) - tokens.start(0)) ==
            "\"bad\ttext\"");
    REQUIRE(tokens.tag(1) == Tag::T_SEMI);
    REQUIRE(tokens.tag(2) == Tag::T_ERR_UNTERMINATED_STRING);
    REQUIRE(tokens.tag(3) == Tag::T_LET);
    REQUIRE(tokens.tag(4) == Tag::T_IDENT);
    REQUIRE(tokens.tag(8) == Tag::T_EOF);
}

TEST_CASE("Lexer handles UTF-8 identifiers and common literal forms",
          "[lexer][literals][unicode]")
{
    constexpr std::string_view source =
        "let café := .5 + 7f + 1_000; '\\x41'";
    const auto tokens = cora::lexer::Lexer(source).lex();

    REQUIRE(tokens.tag(1) == Tag::T_IDENT);
    REQUIRE(source.substr(tokens.start(1), tokens.end(1) - tokens.start(1)) ==
            "café");
    REQUIRE(tokens.tag(3) == Tag::T_FLTLIT);
    REQUIRE(tokens.tag(5) == Tag::T_FLTLIT);
    REQUIRE(tokens.tag(7) == Tag::T_INTLIT);
    REQUIRE(tokens.tag(9) == Tag::T_CHARLIT);
}

TEST_CASE("Lexer accepts alias-name numeric suffixes",
          "[lexer][literals][suffix]")
{
    constexpr std::string_view source =
        "0xFFFF_FFFF_u256 1.5f128 2.0f128 7f128";
    const auto tokens = cora::lexer::Lexer(source).lex();

    REQUIRE(tokens.tag(0) == Tag::T_INTLIT);
    REQUIRE(tokens.tag(1) == Tag::T_FLTLIT);
    REQUIRE(tokens.tag(2) == Tag::T_FLTLIT);
    REQUIRE(tokens.tag(3) == Tag::T_FLTLIT);
    REQUIRE(tokens.tag(4) == Tag::T_EOF);
    REQUIRE(source.substr(tokens.start(0), tokens.end(0) - tokens.start(0)) ==
            "0xFFFF_FFFF_u256");
}

TEST_CASE("Lexer tokenizes lexer.cora without error tokens",
          "[lexer][corpus]")
{
    const std::string path =
        std::string(CORA_SOURCE_DIR) + "/lexer.cora";
    std::ifstream file(path, std::ios::binary);
    REQUIRE(file.good());
    std::ostringstream buffer;
    buffer << file.rdbuf();
    const std::string source = buffer.str();
    REQUIRE_FALSE(source.empty());

    const auto tokens = cora::lexer::Lexer(source).lex();
    REQUIRE_FALSE(tokens.empty());
    REQUIRE(tokens.tag(tokens.size() - 1) == Tag::T_EOF);

    for (std::size_t index = 0; index < tokens.size(); ++index)
    {
        const Tag tag = tokens.tag(index);
        if (tag > Tag::ERROR_START && tag < Tag::ERROR_END)
        {
            INFO("error token at " << tokens.start(index) << ": "
                                   << cora::token_display_name(tag) << " '"
                                   << source.substr(tokens.start(index),
                                                    tokens.end(index) -
                                                        tokens.start(index))
                                   << "'");
            REQUIRE(false);
        }
    }
}
