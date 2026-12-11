/**
 * @file Token.cpp
 * @brief Implements the X-macro-driven token spelling and display tables.
 *
 * Both lookups cover every generated tag group plus the range markers, so
 * diagnostics can name any token without maintaining a second list.
 */

#include <Cora/Lexer/TokenNames.h>

namespace cora
{

    Token::Tag Token::getKeyword(std::string_view text) noexcept
    {
        switch (text.size())
        {
        case 2:
            if (text == "fn")
                return Tag::T_FN;
            if (text == "if")
                return Tag::T_IF;
            if (text == "in")
                return Tag::T_IN;
            break;
        case 3:
            if (text == "let")
                return Tag::T_LET;
            if (text == "var" || text == "mut")
                return Tag::T_VAR;
            if (text == "pub")
                return Tag::T_EXPORT;
            if (text == "for")
                return Tag::T_FOR;
            break;
        case 4:
            if (text == "func")
                return Tag::T_FN;
            if (text == "type" || text == "using")
                return Tag::T_TYPE;
            if (text == "enum")
                return Tag::T_ENUM;
            if (text == "else")
                return Tag::T_ELSE;
            if (text == "true")
                return Tag::T_TRUE;
            if (text == "null")
                return Tag::T_NULLLIT;
            if (text == "bool")
                return Tag::T_TBOOL;
            break;
        case 5:
            if (text == "const")
                return Tag::T_CONST;
            if (text == "while")
                return Tag::T_WHILE;
            if (text == "match")
                return Tag::T_MATCH;
            if (text == "defer")
                return Tag::T_DEFER;
            if (text == "break")
                return Tag::T_BREAK;
            if (text == "false")
                return Tag::T_FALSE;
            break;
        case 6:
            if (text == "import")
                return Tag::T_IMPORT;
            if (text == "struct")
                return Tag::T_STRUCT;
            if (text == "export")
                return Tag::T_EXPORT;
            if (text == "extern")
                return Tag::T_EXTERN;
            if (text == "return")
                return Tag::T_RETURN;
            break;
        case 8:
            if (text == "continue")
                return Tag::T_CONTINUE;
            break;
        default:
            break;
        }
        return Tag::T_IDENT;
    }

    const char *token_tag_name(Token::Tag tag) noexcept
    {
        switch (tag)
        {
#define F(e, n)         \
    case Token::Tag::e: \
        return #e;
            TOKENS_MISC
            TOKENS_KEYWORDS
            TOKENS_PUNCT
            ERROR_TOKENS
#undef F

        case Token::Tag::KEYWORD_START:
            return "KEYWORD_START";
        case Token::Tag::KEYWORD_END:
            return "KEYWORD_END";
        case Token::Tag::PUNCT_START:
            return "PUNCT_START";
        case Token::Tag::PUNCT_END:
            return "PUNCT_END";
        case Token::Tag::ERROR_START:
            return "ERROR_START";
        case Token::Tag::ERROR_END:
            return "ERROR_END";
        case Token::Tag::TOKEN_COUNT:
            return "TOKEN_COUNT";
        }
        return "TOKEN_UNKNOWN";
    }

    const char *token_display_name(Token::Tag tag) noexcept
    {
        switch (tag)
        {
#define F(e, n)         \
    case Token::Tag::e: \
        return n;
            TOKENS_MISC
            TOKENS_KEYWORDS
            TOKENS_PUNCT
            ERROR_TOKENS
#undef F

        case Token::Tag::KEYWORD_START:
            return "keyword start";
        case Token::Tag::KEYWORD_END:
            return "keyword end";
        case Token::Tag::PUNCT_START:
            return "punctuation start";
        case Token::Tag::PUNCT_END:
            return "punctuation end";
        case Token::Tag::ERROR_START:
            return "error token start";
        case Token::Tag::ERROR_END:
            return "error token end";
        case Token::Tag::TOKEN_COUNT:
            return "token count";
        }
        return "unknown token";
    }

} // namespace cora
