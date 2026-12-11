/**
 * @file AST.h
 * @brief Defines the owning Cora syntax tree: compact nodes, tokens, extra
 *        payloads, source text, per-node spans, and incremental declaration
 *        metadata.
 *
 * `AST` owns all storage for one source file. Node, extra-data, and token
 * indices are stable for the lifetime of the tree; appending new declarations
 * never renumbers existing ones, which lets incremental parsing copy a
 * top-level declaration from one tree into another.
 */
#ifndef CORA_AST_AST_H
#define CORA_AST_AST_H

#include <Cora/AST/Node.h>
#include <Cora/AST/NodeList.h>
#include <Cora/Core/DiagnosticCodes.h>
#include <Cora/Lexer/Token.h>
#include <Cora/Lexer/TokenList.h>
#include <Cora/Support/SourceLocation.h>

#include <cstddef>
#include <cstdint>
#include <iosfwd>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace cora::ast
{

    // -----------------------------------------------------------------------
    // Parse diagnostics
    // -----------------------------------------------------------------------
    /**
     * @brief One lexer/parser diagnostic attached to an AST.
     */
    struct ParseError
    {
        diag::Severity severity = diag::Severity::Error;    ///< Diagnostic severity.
        diag::DiagID id = diag::DiagID::err_expected_token; ///< Stable diagnostic ID.
        core::SourceSpan span{};                            ///< Source range associated with the error.
        std::string message;                                ///< Human-readable description.
    };

    // -----------------------------------------------------------------------
    // Top-level declaration range
    //
    // Declarations are parsed contiguously. Storing the node/extra/token/byte
    // ranges lets incremental parsing reuse an entire top-level declaration
    // without walking or cloning it blindly.
    // -----------------------------------------------------------------------
    /**
     * @brief Storage and source ranges occupied by one top-level declaration.
     *
     * All ranges are half-open: `node_begin`/`node_end`, `extra_begin`/
     * `extra_end`, and `start_offset`/`end_offset`.
     */
    struct DeclInfo
    {
        Node::NIndex node = Node::NNull;        ///< Declaration root node.
        Node::NIndex node_begin = Node::NNull;  ///< First node owned by the declaration.
        Node::NIndex node_end = Node::NNull;    ///< One past the last owned node (exclusive).
        Node::EIndex extra_begin = Node::ENull; ///< First extra-data entry.
        Node::EIndex extra_end = Node::ENull;   ///< One past the last extra entry (exclusive).
        Node::TIndex first_token = Node::TNull; ///< First token in the declaration.
        Node::TIndex last_token = Node::TNull;  ///< Last token in the declaration.
        std::uint32_t start_offset = 0;         ///< Byte offset of the first token.
        std::uint32_t end_offset = 0;           ///< Byte offset one past the declaration.
    };

    /**
     * @brief Non-owning view of an `extra_data` list.
     *
     * The view remains valid while the owning `AST` is alive and its
     * `extra_data` vector is not resized past the referenced range.
     */
    struct IndexList
    {
        const Node::NIndex *items = nullptr; ///< First element, or null when empty.
        std::size_t count = 0;               ///< Number of elements.

        /// @brief Returns true when the list contains no elements.
        [[nodiscard]] bool empty() const noexcept { return count == 0; }
        /// @brief Returns the number of elements.
        [[nodiscard]] std::size_t size() const noexcept { return count; }
        /// @brief Returns an iterator to the first element.
        [[nodiscard]] const Node::NIndex *begin() const noexcept { return items; }
        /**
         * @brief Returns an iterator one past the last element.
         *
         * @return End iterator, or `nullptr` for an empty null list.
         */
        [[nodiscard]] const Node::NIndex *end() const noexcept
        {
            return items == nullptr ? nullptr : items + count;
        }
        /**
         * @brief Returns element `index` without bounds checking.
         *
         * @param[in] index Element index; must be less than `count`.
         * @return Element value.
         */
        [[nodiscard]] Node::NIndex operator[](std::size_t index) const noexcept
        {
            return items[index];
        }
    };

    // -----------------------------------------------------------------------
    // AST
    // -----------------------------------------------------------------------
    /**
     * @brief Owning syntax tree for one source file.
     *
     * The tree stores compact nodes, a token pool, extra-data words, and the
     * original source text. `root` names the translation-unit root node;
     * `NNull` means parsing never produced a root. Side tables cache the first
     * and last token of every node so span queries are constant time.
     *
     * Copies are deep and preserve all indices. The tree is not thread-safe;
     * concurrent lowering requires either one tree per worker or external
     * synchronization.
     */
    struct AST
    {
    public:
        using ByteOffset = std::uint32_t;
        using TokenIndex = std::uint32_t;

        using NIndex = Node::NIndex; ///< Node index type.
        using TIndex = Node::TIndex; ///< Token index type.
        using EIndex = Node::EIndex; ///< Extra-data index type.
        using Tag = Node::Tag;       ///< Node tag type.
        using Node = ast::Node;      ///< Node value type.

        static constexpr NIndex NNull = Node::NNull; ///< "No node" sentinel.
        static constexpr EIndex ENull = Node::ENull; ///< "Empty list" sentinel.
        static constexpr TIndex TNull = Node::TNull; ///< "No token" sentinel.

        AST();                                     ///< Creates an empty tree with a null node sentinel.
        AST(const AST &) = default;                ///< Deep-copies every section.
        AST(AST &&) noexcept = default;            ///< Transfers storage without copying.
        AST &operator=(const AST &) = default;     ///< Deep-copies every section.
        AST &operator=(AST &&) noexcept = default; ///< Transfers storage without copying.
        ~AST() = default;                          ///< Releases all owned storage.

        // -------- Storage ----------------------------------------------------
        NodeList<> nodes;                             ///< Compact node columns.
        lexer::TokenList<> tokens;                    ///< Token pool referenced by node main tokens.
        std::vector<NIndex> extra_data{ENull};        ///< Variable-length payload words.
        std::string source;                           ///< Original source text, including trivia.
        core::FileID file_id = core::INVALID_FILE_ID; ///< Stable source identity.

        NIndex root = NNull;            ///< Translation-unit root, or `NNull`.
        std::vector<ParseError> errors; ///< Diagnostics produced while parsing.
        std::vector<DeclInfo> decls;    ///< Top-level declarations in source order.

        // Side tables for O(1) source spans. They are kept parallel to the
        // node arrays and survive incremental subtree copies.
        std::vector<TIndex> node_first_token; ///< Per-node first token.
        std::vector<TIndex> node_last_token;  ///< Per-node last token.

        /// @brief Removes every node, token, payload, and diagnostic.
        void clear();
        /**
         * @brief Reserves storage for nodes, extra words, and tokens.
         *
         * @param[in] node_capacity Number of nodes to reserve.
         * @param[in] extra_capacity Number of extra-data words to reserve.
         * @param[in] token_capacity Number of tokens to reserve.
         */
        void reserve(std::size_t node_capacity,
                     std::size_t extra_capacity = 0,
                     std::size_t token_capacity = 0);

        // -------- Node construction -----------------------------------------
        /**
         * @brief Appends a node without an explicit payload.
         *
         * @param[in] tag Node kind.
         * @param[in] main_token Primary token, or `TNull`.
         * @return Index of the appended node.
         */
        NIndex addNode(Tag tag, TIndex main_token = TNull);
        /**
         * @brief Appends a node with an explicit payload.
         *
         * @param[in] tag Node kind.
         * @param[in] main_token Primary token, or `TNull`.
         * @param[in] data Tag-specific payload.
         * @return Index of the appended node.
         */
        NIndex addNode(Tag tag, TIndex main_token, const Node::Data &data);
        /**
         * @brief Appends a node with a payload and an explicit token range.
         *
         * @param[in] tag Node kind.
         * @param[in] main_token Primary token, or `TNull`.
         * @param[in] data Tag-specific payload.
         * @param[in] first_token First token owned by the node.
         * @param[in] last_token Last token owned by the node.
         * @return Index of the appended node.
         */
        NIndex addNode(Tag tag, TIndex main_token, const Node::Data &data,
                       TIndex first_token, TIndex last_token);

        /**
         * @brief Replaces a node's payload.
         *
         * @param[in] index Node index.
         * @param[in] data New payload.
         */
        void setNodeData(NIndex index, const Node::Data &data);
        /**
         * @brief Replaces a node's cached token range.
         *
         * @param[in] index Node index.
         * @param[in] first_token First token owned by the node.
         * @param[in] last_token Last token owned by the node.
         */
        void setNodeRange(NIndex index, TIndex first_token, TIndex last_token);

        /// @brief Returns the number of nodes.
        [[nodiscard]] std::size_t nodeCount() const noexcept
        {
            return nodes.size();
        }
        /**
         * @brief Returns the tag of node `index`.
         *
         * @param[in] index Node index.
         * @return Node tag.
         */
        [[nodiscard]] Tag tag(NIndex index) const noexcept
        {
            return nodes.tag(index);
        }
        /**
         * @brief Returns the main token of node `index`.
         *
         * @param[in] index Node index.
         * @return Token index.
         */
        [[nodiscard]] TIndex mainToken(NIndex index) const noexcept
        {
            return nodes.mainToken(index);
        }
        /**
         * @brief Returns the payload of node `index`.
         *
         * @param[in] index Node index.
         * @return Const reference to the payload.
         */
        [[nodiscard]] const Node::Data &data(NIndex index) const noexcept
        {
            return nodes.data(index);
        }
        /**
         * @brief Materializes node `index`.
         *
         * @param[in] index Node index.
         * @return Node value.
         */
        [[nodiscard]] Node node(NIndex index) const noexcept
        {
            return nodes[index];
        }
        /**
         * @brief Returns the first token owned by a node.
         *
         * @param[in] index Node index.
         * @return First token, or `TNull` when unknown.
         */
        [[nodiscard]] TIndex firstToken(NIndex index) const noexcept;
        /**
         * @brief Returns the last token owned by a node.
         *
         * @param[in] index Node index.
         * @return Last token, or `TNull` when unknown.
         */
        [[nodiscard]] TIndex lastToken(NIndex index) const noexcept;

        // -------- Extra data -------------------------------------------------
        /**
         * @brief Appends a range of node indices to `extra_data`.
         *
         * @param[in] items First element; may be null when `count` is zero.
         * @param[in] count Number of elements.
         * @return Offset of the first appended element.
         */
        EIndex addExtra(const NIndex *items, std::size_t count);
        /**
         * @brief Appends a vector of node indices to `extra_data`.
         *
         * @param[in] items Elements to append.
         * @return Offset of the first appended element.
         */
        EIndex addExtra(const std::vector<NIndex> &items);
        /**
         * @brief Returns a view of `count` elements starting at `at`.
         *
         * @param[in] at First extra-data index.
         * @param[in] count Number of elements.
         * @return Non-owning list view, clamped to the available data.
         */
        [[nodiscard]] IndexList extra(EIndex at, std::uint32_t count) const;

        /**
         * @brief Returns the type annotation of a parameter.
         *
         * @param[in] param Parameter node.
         * @return Type node, or `NNull`.
         */
        [[nodiscard]] NIndex paramType(NIndex param) const noexcept;
        /**
         * @brief Returns the default value of a parameter.
         *
         * @param[in] param Parameter node.
         * @return Default-value node, or `NNull`.
         */
        [[nodiscard]] NIndex paramDefault(NIndex param) const noexcept;

        /**
         * @brief Returns the parameter nodes of a function declaration.
         *
         * @param[in] fn Function node.
         * @return Parameter list; does not include the return-type entry.
         */
        [[nodiscard]] IndexList parameters(NIndex fn) const noexcept;
        /**
         * @brief Returns the return-type node of a function declaration.
         *
         * @param[in] fn Function node.
         * @return Return-type node, or `NNull` when omitted.
         */
        [[nodiscard]] NIndex returnType(NIndex fn) const noexcept;

        // -------- Tokens / source -------------------------------------------
        /**
         * @brief Replaces the token pool with a copy of `pool`.
         *
         * @param[in] pool Tokens to copy.
         */
        void copyTokens(const lexer::TokenList<> &pool);
        /// @brief Returns the number of non-sentinel tokens.
        [[nodiscard]] std::size_t contentTokenCount() const noexcept;
        /**
         * @brief Returns token `index`.
         *
         * @param[in] index Token index.
         * @return Token value, or a default token when out of range.
         */
        [[nodiscard]] Token token(TIndex index) const;
        /**
         * @brief Returns the source spelling of token `index`.
         *
         * @param[in] index Token index.
         * @return Source slice, or an empty view for a null token.
         */
        [[nodiscard]] std::string_view tokenText(TIndex index) const;
        /**
         * @brief Returns the source span of token `index`.
         *
         * @param[in] index Token index.
         * @return Span; invalid when the token has no source range.
         */
        [[nodiscard]] core::SourceSpan tokenSpan(TIndex index) const;
        /**
         * @brief Returns the 32-bit source location of token `index`.
         *
         * @param[in] index Token index.
         * @return Token location; `{0, 0}` for a null or out-of-range token.
         */
        [[nodiscard]] Token::Loc tokenLoc(TIndex index) const noexcept;
        /**
         * @brief Returns the source spelling of token `index`.
         *
         * This is a convenience alias for `tokenText` used by passes that
         * treat tokens as their decoded value.
         *
         * @param[in] index Token index.
         * @return Source slice, or an empty view for a null token.
         */
        [[nodiscard]] std::string_view tokenVal(TIndex index) const noexcept;
        /**
         * @brief Returns the source span covered by a node.
         *
         * @param[in] index Node index.
         * @return Span from the node's first through last token.
         */
        [[nodiscard]] core::SourceSpan span(NIndex index) const;

        // -------- Incremental support ---------------------------------------
        /**
         * @brief Copies one top-level declaration from another tree.
         *
         * @param[in] src Source tree; must outlive the call.
         * @param[in] decl Declaration range in `src`.
         * @param[in] token_delta Offset added to copied token indices.
         * @param[in] byte_delta Offset added to copied source byte ranges.
         * @return Description of the copied range in this tree.
         */
        DeclInfo appendDeclaration(const AST &src, const DeclInfo &decl,
                                   std::int64_t token_delta,
                                   std::int64_t byte_delta);

        /**
         * @brief Appends a parse diagnostic.
         *
         * @param[in] error Diagnostic to append.
         */
        void appendError(const ParseError &error) { errors.push_back(error); }

        // -------- Queries / debugging ---------------------------------------
        /// @brief Returns true when at least one parse error was recorded.
        [[nodiscard]] bool hasErrors() const noexcept { return !errors.empty(); }
        /// @brief Returns the number of recorded parse errors.
        [[nodiscard]] std::size_t errorCount() const noexcept
        {
            return errors.size();
        }
        /**
         * @brief Writes a textual dump of the tree to `out`.
         *
         * @param[in,out] out Destination stream.
         */
        void dump(std::ostream &out) const;
        /**
         * @brief Validates node, extra-data, token, and span invariants.
         *
         * @param[out] error Optional first-failure message.
         * @return True when every reference is in range and spans agree.
         */
        [[nodiscard]] bool validate(std::string *error = nullptr) const;

    private:
        /**
         * @brief Ensures node index zero exists and is the null sentinel.
         */
        void ensureNodeSentinel();
    };

} // namespace cora::ast

#endif // CORA_AST_AST_H
