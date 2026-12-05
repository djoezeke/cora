#ifndef CORA_LEXER_TOKENLIST_H
#define CORA_LEXER_TOKENLIST_H

#include <Cora/Lexer/Token.h>
#include <Cora/Support/MultiArrayList.h>
#include <cstddef>
#include <memory>

REGISTER_MULTI_ARRAY_STRUCT(::cora::Token, tag, loc);

namespace cora::lexer
{

    template <typename Allocator = std::allocator<Token>>
    class TokenList final : public MultiArrayList<Token, Allocator>
    {
        using Super = MultiArrayList<Token, Allocator>;

    public:
        using Super::Super;
        using typename Super::Field;
        using typename Super::Slice;

        using TIndex = Token::TIndex;

        [[nodiscard]] Token::Tag tag(std::size_t index) const noexcept
        {
            return this->template item<Field::tag>(index);
        }

        [[nodiscard]] Token::Loc loc(std::size_t index) const noexcept
        {
            return this->template item<Field::loc>(index);
        }

        [[nodiscard]] std::size_t start(std::size_t index) const noexcept
        {
            return loc(index).start;
        }

        [[nodiscard]] std::size_t end(std::size_t index) const noexcept
        {
            return loc(index).end;
        }

        [[nodiscard]] Token token(std::size_t index) const noexcept
        {
            return (*this)[index];
        }

        void allocate(Token::Tag tag, std::size_t start, std::size_t end)
        {
            Token value{};
            value.tag = tag;
            value.loc =
                Token::Loc{static_cast<std::uint32_t>(start),
                           static_cast<std::uint32_t>(end)};
            this->append(value);
        }

        void truncate(std::size_t length)
        {
            if (length >= this->size())
            {
                return;
            }
            this->template items<Field::tag>().resize(length);
            this->template items<Field::loc>().resize(length);
        }
    };

} // namespace cora::lexer

#endif // CORA_LEXER_TOKENLIST_H
