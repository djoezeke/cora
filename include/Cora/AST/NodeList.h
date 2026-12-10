/**
 * @file NodeList.h
 * @brief Defines the structure-of-arrays storage for AST nodes.
 *
 * Tags, main-token indices, and payloads are kept in independent arrays so
 * parser passes can scan the compact tag column without loading payloads.
 * Every array has the same length; `add` is the only operation that grows it.
 */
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
    /**
     * @brief Structure-of-arrays container for AST nodes.
     *
     * Node indices are positions in the three parallel arrays and remain valid
     * until the list is cleared or reallocated by growth. The container is not
     * thread-safe and does not validate index bounds in release builds.
     *
     * @tparam Allocator Allocator whose value type is rebound for each column.
     */
    template <typename Allocator = std::allocator<Node>>
    class NodeList final
    {
        /// Allocator rebound for the tag column.
        using TagAllocator =
            typename std::allocator_traits<Allocator>::template rebind_alloc<Node::Tag>;
        /// Allocator rebound for the main-token column.
        using TokenAllocator =
            typename std::allocator_traits<Allocator>::template rebind_alloc<Node::TIndex>;
        /// Allocator rebound for the payload column.
        using DataAllocator =
            typename std::allocator_traits<Allocator>::template rebind_alloc<Node::Data>;

    public:
        using NIndex = Node::NIndex; ///< Node index type.
        using TIndex = Node::TIndex; ///< Token index type.

        /// @brief Removes every node without releasing capacity.
        void clear() noexcept
        {
            tags_.clear();
            main_tokens_.clear();
            data_.clear();
        }

        /**
         * @brief Reserves capacity in every column.
         *
         * @param[in] capacity Number of nodes to reserve.
         */
        void reserve(std::size_t capacity)
        {
            tags_.reserve(capacity);
            main_tokens_.reserve(capacity);
            data_.reserve(capacity);
        }

        /// @brief Returns the number of stored nodes.
        [[nodiscard]] std::size_t size() const noexcept { return tags_.size(); }
        /// @brief Returns true when no nodes are stored.
        [[nodiscard]] bool empty() const noexcept { return tags_.empty(); }

        /**
         * @brief Returns the tag of node `index`.
         *
         * @param[in] index Node index.
         * @return Node tag.
         */
        [[nodiscard]] Node::Tag tag(std::size_t index) const noexcept
        {
            return tags_[index];
        }

        /**
         * @brief Returns the main token of node `index`.
         *
         * @param[in] index Node index.
         * @return Token index, or `Node::TNull`.
         */
        [[nodiscard]] TIndex mainToken(std::size_t index) const noexcept
        {
            return main_tokens_[index];
        }

        /**
         * @brief Returns the payload of node `index`.
         *
         * @param[in] index Node index.
         * @return Const reference to the payload.
         */
        [[nodiscard]] const Node::Data &data(std::size_t index) const noexcept
        {
            return data_[index];
        }

        /**
         * @brief Returns the payload of node `index` for mutation.
         *
         * @param[in] index Node index.
         * @return Mutable reference to the payload.
         */
        [[nodiscard]] Node::Data &data(std::size_t index) noexcept
        {
            return data_[index];
        }

        /**
         * @brief Materializes node `index` as a value.
         *
         * @param[in] index Node index.
         * @return Node combining the tag, main token, and payload columns.
         */
        [[nodiscard]] Node operator[](std::size_t index) const noexcept
        {
            return Node{tag(index), mainToken(index), data(index)};
        }

        /**
         * @brief Appends a node and returns its index.
         *
         * @param[in] tag Node kind.
         * @param[in] main_token Primary token, or `Node::TNull`.
         * @param[in] data Tag-specific payload.
         * @return Index of the appended node.
         */
        [[nodiscard]] NIndex add(Node::Tag tag, TIndex main_token,
                                 const Node::Data &data)
        {
            const NIndex index = static_cast<NIndex>(tags_.size());
            tags_.push_back(tag);
            main_tokens_.push_back(main_token);
            data_.push_back(data);
            return index;
        }

        /**
         * @brief Replaces the payload of node `index`.
         *
         * @param[in] index Node index.
         * @param[in] data New payload.
         */
        void setData(std::size_t index, const Node::Data &data)
        {
            data_[index] = data;
        }

    private:
        std::vector<Node::Tag, TagAllocator> tags_; ///< Tag column.
        std::vector<TIndex, TokenAllocator> main_tokens_; ///< Main-token column.
        std::vector<Node::Data, DataAllocator> data_; ///< Payload column.
    };

} // namespace cora::ast

#endif // CORA_AST_NODELIST_H
