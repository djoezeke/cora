#ifndef CORA_LEXER_LEXER_H
#define CORA_LEXER_LEXER_H

#include <Cora/Lexer/Config.h>
#include <Cora/Lexer/TokenList.h>
#include <cstddef>
#include <string_view>

namespace cora::lexer
{

    class Lexer final
    {
    public:
        explicit Lexer(std::string_view source, Config config = {}) noexcept
            : m_source(source), m_config(config)
        {
        }

        [[nodiscard]] Token next() noexcept;
        [[nodiscard]] TokenList<> lex();

    private:
        [[nodiscard]] Token scanToken() noexcept;
        [[nodiscard]] Token makeToken(Token::Tag tag, std::size_t start) const noexcept;
        [[nodiscard]] bool skipTrivia(Token &documentation) noexcept;
        [[nodiscard]] Token scanString(char quote, std::size_t start) noexcept;
        [[nodiscard]] Token scanNumber(std::size_t start) noexcept;
        [[nodiscard]] Token scanIdentifier(std::size_t start) noexcept;

        std::string_view m_source;
        Config m_config;
        std::size_t m_pos = 0;
        bool m_finished = false;
    };

} // namespace cora::lexer

#endif // CORA_LEXER_LEXER_H
