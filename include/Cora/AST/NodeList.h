#ifndef CORA_AST_NODELIST_H
#define CORA_AST_NODELIST_H

#include <Cora/AST/Node.h>

#include <cstddef>
#include <memory>
#include <vector>

namespace cora::ast
{

    // Tags, token indices, and payloads are kept in independent arrays so
    // parser passes can scan the compact tag column without loading payloads.
    template <typename Allocator = std::allocator<Node>>
    class NodeList final
    {
        using TagAllocator =
            typename std::allocator_traits<Allocator>::template rebind_alloc<Node::Tag>;
        using TokenAllocator =
            typename std::allocator_traits<Allocator>::template rebind_alloc<Node::TIndex>;
        using DataAllocator =
            typename std::allocator_traits<Allocator>::template rebind_alloc<Node::Data>;

    public:
        using NIndex = Node::NIndex;
        using TIndex = Node::TIndex;

        void clear() noexcept
        {
            tags_.clear();
            main_tokens_.clear();
            data_.clear();
        }

        void reserve(std::size_t capacity)
        {
            tags_.reserve(capacity);
            main_tokens_.reserve(capacity);
            data_.reserve(capacity);
        }

        [[nodiscard]] std::size_t size() const noexcept { return tags_.size(); }
        [[nodiscard]] bool empty() const noexcept { return tags_.empty(); }

        [[nodiscard]] Node::Tag tag(std::size_t index) const noexcept
        {
            return tags_[index];
        }

        [[nodiscard]] TIndex mainToken(std::size_t index) const noexcept
        {
            return main_tokens_[index];
        }

        [[nodiscard]] const Node::Data &data(std::size_t index) const noexcept
        {
            return data_[index];
        }

        [[nodiscard]] Node::Data &data(std::size_t index) noexcept
        {
            return data_[index];
        }

        [[nodiscard]] Node operator[](std::size_t index) const noexcept
        {
            return Node{tag(index), mainToken(index), data(index)};
        }

        [[nodiscard]] NIndex add(Node::Tag tag, TIndex main_token,
                                 const Node::Data &data)
        {
            const NIndex index = static_cast<NIndex>(tags_.size());
            tags_.push_back(tag);
            main_tokens_.push_back(main_token);
            data_.push_back(data);
            return index;
        }

        void setData(std::size_t index, const Node::Data &data)
        {
            data_[index] = data;
        }

    private:
        std::vector<Node::Tag, TagAllocator> tags_;
        std::vector<TIndex, TokenAllocator> main_tokens_;
        std::vector<Node::Data, DataAllocator> data_;
    };

} // namespace cora::ast

#endif // CORA_AST_NODELIST_H
