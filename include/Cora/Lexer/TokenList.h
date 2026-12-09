#ifndef CORA_LEXER_TOKENLIST_H
#define CORA_LEXER_TOKENLIST_H

#include <Cora/Lexer/Token.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

namespace cora::lexer
{

    template <typename Allocator = std::allocator<Token>>
    class TokenList final
    {
    public:
        using size_type = std::size_t;

        void append(const Token &token) { tokens_.push_back(token); }
        void append(Token &&token) { tokens_.push_back(std::move(token)); }

        void reserve(size_type capacity) { tokens_.reserve(capacity); }
        void clear() noexcept { tokens_.clear(); }

        [[nodiscard]] bool empty() const noexcept { return tokens_.empty(); }
        [[nodiscard]] size_type size() const noexcept { return tokens_.size(); }

        [[nodiscard]] Token::Tag tag(size_type index) const noexcept
        {
            return tokens_[index].tag;
        }

        [[nodiscard]] std::uint32_t start(size_type index) const noexcept
        {
            return tokens_[index].loc.start;
        }

        [[nodiscard]] std::uint32_t end(size_type index) const noexcept
        {
            return tokens_[index].loc.end;
        }

        [[nodiscard]] Token token(size_type index) const
        {
            return tokens_.at(index);
        }

    private:
        std::vector<Token, Allocator> tokens_;
    };

} // namespace cora::lexer

#endif // CORA_LEXER_TOKENLIST_H
