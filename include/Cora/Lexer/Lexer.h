/**
 * @file Lexer.h
 * @brief Declares the Cora lexer that turns source bytes into tokens.
 */
#ifndef CORA_LEXER_LEXER_H
#define CORA_LEXER_LEXER_H

#include <Cora/Lexer/Config.h>
#include <Cora/Lexer/TokenList.h>
#include <cstddef>
#include <string_view>

namespace cora::lexer
{

    /**
     * @brief Single-pass lexer over one immutable source buffer.
     *
     * The lexer borrows the source view for its entire lifetime and advances
     * an internal byte cursor. `next()` is the streaming interface; `lex()`
     * repeatedly calls it and returns an owning token list. The lexer is not
     * thread-safe, but independent instances may run concurrently.
     */
    class Lexer final
    {
    public:
        /**
         * @brief Creates a lexer over `source`.
         *
         * @param[in] source Source bytes; must outlive the lexer.
         * @param[in] config Lexer policy.
         */
        explicit Lexer(std::string_view source, Config config = {}) noexcept
            : m_source(source), m_config(config)
        {
        }

        /**
         * @brief Scans and returns the next token.
         *
         * Returns `T_EOF` once the buffer is exhausted; subsequent calls keep
         * returning `T_EOF`.
         *
         * @return Next token, including error tokens.
         */
        [[nodiscard]] Token next() noexcept;
        /**
         * @brief Scans the remaining source into an owning token list.
         *
         * @return All tokens through the terminating `T_EOF`.
         */
        [[nodiscard]] TokenList<> lex();

    private:
        /**
         * @brief Dispatches on the current character and scans one token.
         *
         * @return Scanned token.
         */
        [[nodiscard]] Token scanToken() noexcept;
        /**
         * @brief Builds a token from `start` through the current cursor.
         *
         * @param[in] tag Token category.
         * @param[in] start Byte offset where the token began.
         * @return Token with a half-open source range.
         */
        [[nodiscard]] Token makeToken(Token::Tag tag, std::size_t start) const noexcept;
        /**
         * @brief Skips whitespace and comments.
         *
         * @param[out] documentation Documentation comment collected while
         *        skipping trivia, or `T_EOF` when none was seen.
         * @return True when a documentation comment was collected.
         */
        [[nodiscard]] bool skipTrivia(Token &documentation) noexcept;
        /**
         * @brief Scans a string or character literal.
         *
         * @param[in] quote Opening quote character.
         * @param[in] start Byte offset of the opening quote.
         * @return Literal or error token.
         */
        [[nodiscard]] Token scanString(char quote, std::size_t start) noexcept;
        /**
         * @brief Scans a numeric literal.
         *
         * @param[in] start Byte offset of the first digit.
         * @return Numeric literal or error token.
         */
        [[nodiscard]] Token scanNumber(std::size_t start) noexcept;
        /**
         * @brief Scans an identifier or keyword.
         *
         * @param[in] start Byte offset of the first identifier character.
         * @return Identifier, keyword, or error token.
         */
        [[nodiscard]] Token scanIdentifier(std::size_t start) noexcept;

        std::string_view m_source; ///< Borrowed source buffer.
        Config m_config;           ///< Lexer policy.
        std::size_t m_pos = 0;     ///< Current byte offset.
        bool m_finished = false;   ///< True after `T_EOF` has been emitted.
    };

} // namespace cora::lexer

#endif // CORA_LEXER_LEXER_H
