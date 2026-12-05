#ifndef CORA_LEXER_TOKENNAMES_H
#define CORA_LEXER_TOKENNAMES_H

#include <Cora/Lexer/Token.h>

namespace cora
{

    [[nodiscard]] const char *token_tag_name(Token::Tag tag) noexcept;
    [[nodiscard]] const char *token_display_name(Token::Tag tag) noexcept;

} // namespace cora

#endif // CORA_LEXER_TOKENNAMES_H
