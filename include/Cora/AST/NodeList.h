#ifndef CORA_AST_NODELIST_H
#define CORA_AST_NODELIST_H

#include <Cora/AST/Node.h>
#include <Cora/Support/MultiArrayList.h>

REGISTER_MULTI_ARRAY_STRUCT(::cora::ast::Node, tag, main_token, data);

namespace cora::ast
{

    // -----------------------------------------------------------------------
    // NodeList — structure-of-arrays node storage
    //
    // This is Cora's equivalent of Zig's `Ast.NodeList = MultiArrayList(Node)`.
    // Tags, main tokens and payloads live in three independent contiguous
    // arrays. The parser can scan tags linearly without pulling 20-byte nodes
    // through the cache, and the AST stays compact.
    // -----------------------------------------------------------------------
    template <typename Allocator = std::allocator<Node>>
    class NodeList final : public MultiArrayList<Node, Allocator>
    {
        using Super = MultiArrayList<Node, Allocator>;

    public:
        using Super::Super;
        using typename Super::Field;
        using typename Super::Slice;

        using NIndex = Node::NIndex;
        using TIndex = Node::TIndex;

        [[nodiscard]] Node::Tag tag(std::size_t index) const noexcept
        {
            return this->template item<Field::tag>(index);
        }

        [[nodiscard]] TIndex mainToken(std::size_t index) const noexcept
        {
            return this->template item<Field::main_token>(index);
        }

        [[nodiscard]] const Node::Data &data(std::size_t index) const noexcept
        {
            return this->template item<Field::data>(index);
        }

        [[nodiscard]] Node::Data &data(std::size_t index) noexcept
        {
            return this->template item<Field::data>(index);
        }

        [[nodiscard]] NIndex add(Node::Tag tag, TIndex main_token,
                                 const Node::Data &data)
        {
            return static_cast<NIndex>(Super::add(Node{tag, main_token, data}));
        }

        void setData(std::size_t index, const Node::Data &data)
        {
            this->template item<Field::data>(index) = data;
        }
    };

} // namespace cora::ast

#endif // CORA_AST_NODELIST_H
