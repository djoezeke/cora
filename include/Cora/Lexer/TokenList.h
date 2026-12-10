/**
 * @file TokenList.h
 * @brief Defines the owning, index-stable token sequence used by the lexer and
 *        parser.
 */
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

    /**
     * @brief Owning sequence of tokens with positional access.
     *
     * Tokens are stored contiguously and addressed by 32-bit index. Appending
     * may reallocate, so previously obtained element references are not
     * stable; indices are. The list performs bounds checking only through
     * `token()`; the column accessors assume a valid index.
     *
     * @tparam Allocator Allocator for the token vector.
     */
    template <typename Allocator = std::allocator<Token>>
    class TokenList final
    {
    public:
        using size_type = std::size_t; ///< Number of tokens / index type.

        /**
         * @brief Appends a copy of `token`.
         *
         * @param[in] token Token to append.
         */
        void append(const Token &token) { tokens_.push_back(token); }
        /**
         * @brief Appends `token` by move.
         *
         * @param[in] token Token to append.
         */
        void append(Token &&token) { tokens_.push_back(std::move(token)); }

        /**
         * @brief Reserves capacity for `capacity` tokens.
         *
         * @param[in] capacity Number of tokens to reserve.
         */
        void reserve(size_type capacity) { tokens_.reserve(capacity); }
        /// @brief Removes every token without releasing capacity.
        void clear() noexcept { tokens_.clear(); }

        /// @brief Returns true when no tokens are stored.
        [[nodiscard]] bool empty() const noexcept { return tokens_.empty(); }
        /// @brief Returns the number of stored tokens.
        [[nodiscard]] size_type size() const noexcept { return tokens_.size(); }

        /**
         * @brief Returns the tag of token `index`.
         *
         * @param[in] index Token index; must be in range.
         * @return Token category.
         */
        [[nodiscard]] Token::Tag tag(size_type index) const noexcept
        {
            return tokens_[index].tag;
        }

        /**
         * @brief Returns the start byte offset of token `index`.
         *
         * @param[in] index Token index; must be in range.
         * @return Half-open range start.
         */
        [[nodiscard]] std::uint32_t start(size_type index) const noexcept
        {
            return tokens_[index].loc.start;
        }

        /**
         * @brief Returns the end byte offset of token `index`.
         *
         * @param[in] index Token index; must be in range.
         * @return Half-open range end.
         */
        [[nodiscard]] std::uint32_t end(size_type index) const noexcept
        {
            return tokens_[index].loc.end;
        }

        /**
         * @brief Returns a bounds-checked copy of token `index`.
         *
         * @param[in] index Token index.
         * @return Token value.
         * @throws std::out_of_range When `index` is not in range.
         */
        [[nodiscard]] Token token(size_type index) const
        {
            return tokens_.at(index);
        }

    private:
        std::vector<Token, Allocator> tokens_; ///< Contiguous token storage.
    };

} // namespace cora::lexer

#endif // CORA_LEXER_TOKENLIST_H
