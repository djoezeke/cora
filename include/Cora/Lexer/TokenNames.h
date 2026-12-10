/**
 * @file TokenNames.h
 * @brief Declares stable spelling lookups for token tags.
 */
#ifndef CORA_LEXER_TOKENNAMES_H
#define CORA_LEXER_TOKENNAMES_H

#include <Cora/Lexer/Token.h>

namespace cora
{

    /**
     * @brief Returns the canonical source spelling of a token tag.
     *
     * Keywords and punctuation return their source text; other tags return
     * their enumerator-style names such as `"T_IDENT"`.
     *
     * @param[in] tag Token tag.
     * @return Static spelling; never null.
     */
    [[nodiscard]] const char *token_tag_name(Token::Tag tag) noexcept;
    /**
     * @brief Returns the human-readable display name of a token tag.
     *
     * @param[in] tag Token tag.
     * @return Static description such as `"identifier"` or `"end of file"`.
     */
    [[nodiscard]] const char *token_display_name(Token::Tag tag) noexcept;

} // namespace cora

#endif // CORA_LEXER_TOKENNAMES_H
