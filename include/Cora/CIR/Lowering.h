/**
 * @file Lowering.h
 * @brief Declares the source-to-CIR lowering pass.
 *
 * `Lowerer` walks a parsed `ast::AST`, emits packed CIR instructions through
 * `Builder`, and annotates them with canonical types, lazy source locations,
 * and structured control-flow metadata. The pass performs no semantic
 * analysis: unresolved identifiers become symbol references, and source-level
 * type spellings are interned directly.
 */
#ifndef CORA_CIR_LOWERING_H
#define CORA_CIR_LOWERING_H

#include <Cora/AST/AST.h>
#include <Cora/CIR/Builder.h>
#include <Cora/CIR/CIR.h>

#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace cora::support
{
    class InternPool; ///< Canonical symbol/string storage supplied by the driver.
}

namespace cora::cir
{

    /**
     * @brief Error raised when a source construct cannot be lowered.
     *
     * The exception message is user-facing and is reported as a diagnostic by
     * the compilation unit.
     */
    class LoweringError : public std::runtime_error
    {
    public:
        using std::runtime_error::runtime_error; ///< Inherits message construction.
    };

    /**
     * @brief Lowers parsed Cora source into typed CIR.
     *
     * One `Lowerer` instance lowers one `AST` into one `CIR`. The AST must
     * outlive the lowerer, and the CIR must outlive every `InstRef` produced.
     * The pass is single-threaded; separate instances may lower independent
     * files concurrently.
     *
     * When a `support::InternPool` is supplied, top-level symbols are emitted
     * as resolved `symbol_ref` instructions carrying canonical `SymbolId`s;
     * otherwise names remain unresolved `symbol` instructions. The pool is
     * borrowed and must outlive the lowerer.
     */
    class Lowerer
    {
    public:
        /**
         * @brief Creates a lowerer for one parsed file.
         *
         * @param[in] ast Parsed syntax tree; must outlive this lowerer.
         * @param[out] cir Destination representation; must outlive this
         *        lowerer and is appended to, not cleared.
         * @param[in] pool Optional canonical symbol pool; may be `nullptr`.
         */
        Lowerer(const ast::AST &ast, CIR &cir,
                support::InternPool *pool = nullptr);

        /**
         * @brief Lowers every supported top-level declaration into CIR.
         *
         * Declarations are emitted in source order. Unsupported top-level
         * forms are skipped; malformed forms raise `LoweringError`.
         *
         * @throws LoweringError When a supported construct is invalid or
         *         cannot be represented.
         */
        void lower();

    private:
        using Scope = std::unordered_map<std::string, InstRef>; ///< Name-to-slot map.

        /**
         * @brief Break/continue sites awaiting patch once a loop is built.
         */
        struct LoopContext
        {
            std::vector<InstRef> break_sites;    ///< Forward branches to the exit.
            std::vector<InstRef> continue_sites; ///< Forward branches to the header.
        };

        /**
         * @brief Cached layout for a lowered struct type.
         */
        struct StructInfo
        {
            uint32_t type_id = 0;                                  ///< Index into `CIR::type_table`.
            std::vector<std::string> field_names;                  ///< Fields in declaration order.
            std::vector<uint32_t> field_types;                     ///< Field type indices.
            std::unordered_map<std::string, uint32_t> field_index; ///< Field ordinal lookup.
            std::unordered_map<std::string, uint32_t> methods;     ///< Method name to function ref.
        };

        // ---- declarations ------------------------------------------------
        /**
         * @brief Pre-registers a struct declaration so methods and fields can
         *        refer to it before its definition is lowered.
         *
         * @param[in] node Struct declaration node.
         */
        void register_struct(ast::Node::NIndex node);
        /**
         * @brief Emits a struct type declaration.
         *
         * @param[in] node Struct declaration node.
         */
        void emit_struct(ast::Node::NIndex node);
        /**
         * @brief Builds and interns the function type for a declaration.
         *
         * @param[in] fn_node Function declaration node.
         * @return Interned function type index.
         */
        uint32_t build_function_type(ast::Node::NIndex fn_node);
        /**
         * @brief Lowers one function declaration and its body.
         *
         * @param[in] fn_node Function declaration node.
         * @param[in] fn_type Interned function type index.
         */
        void lower_fn_decl(ast::Node::NIndex fn_node, uint32_t fn_type);

        // ---- statements ---------------------------------------------------
        /**
         * @brief Lowers one statement node.
         *
         * @param[in] node Statement node.
         * @return Reference to the emitted instruction, or an invalid
         *         reference when the statement produces no instruction.
         */
        InstRef lower_stmt(ast::Node::NIndex node);
        /**
         * @brief Lowers a braced block and opens a nested scope.
         *
         * @param[in] node Block node.
         * @return Reference to the block instruction, or the last statement
         *         reference when no block is required.
         */
        InstRef lower_block(ast::Node::NIndex node);
        /**
         * @brief Lowers a function or loop body without opening a scope.
         *
         * @param[in] node Body node.
         * @return Reference to the emitted block or statement.
         */
        InstRef lower_body(ast::Node::NIndex node);
        /**
         * @brief Lowers a `let`/`const` binding into a stack slot.
         *
         * @param[in] node Binding node.
         * @return Reference to the slot or store instruction.
         */
        InstRef lower_let(ast::Node::NIndex node);
        /**
         * @brief Lowers an assignment into a place.
         *
         * @param[in] node Assignment node.
         * @return Reference to the store instruction.
         */
        InstRef lower_assign(ast::Node::NIndex node);
        /**
         * @brief Lowers an `if`/`else` statement into blocks and branches.
         *
         * @param[in] node Conditional node.
         * @return Reference to the conditional branch or enclosing block.
         */
        InstRef lower_if(ast::Node::NIndex node);
        /**
         * @brief Lowers a `while` loop into a header, body, and exit block.
         *
         * @param[in] node Loop node.
         * @return Reference to the loop instruction.
         */
        InstRef lower_while(ast::Node::NIndex node);
        /**
         * @brief Lowers a C-style `for` loop.
         *
         * @param[in] node Loop node.
         * @return Reference to the loop instruction.
         */
        InstRef lower_for(ast::Node::NIndex node);
        /**
         * @brief Lowers a range-based `for` loop over an array or slice.
         *
         * @param[in] node Loop node.
         * @return Reference to the loop instruction.
         */
        InstRef lower_for_range(ast::Node::NIndex node);
        /**
         * @brief Lowers a `return` statement.
         *
         * @param[in] node Return node.
         * @return Reference to the return instruction.
         */
        InstRef lower_return(ast::Node::NIndex node);
        /**
         * @brief Lowers `break` into a forward branch to the loop exit.
         *
         * @param[in] node Break node.
         * @return Reference to the forward branch.
         * @throws LoweringError When used outside a loop.
         */
        InstRef lower_break(ast::Node::NIndex node);
        /**
         * @brief Lowers `continue` into a forward branch to the loop header.
         *
         * @param[in] node Continue node.
         * @return Reference to the forward branch.
         * @throws LoweringError When used outside a loop.
         */
        InstRef lower_continue(ast::Node::NIndex node);
        /**
         * @brief Records a deferred statement for emission at block exit.
         *
         * @param[in] node Defer node.
         * @return Invalid reference; defer emits no instruction at its site.
         */
        InstRef lower_defer(ast::Node::NIndex node);

        // ---- expressions ---------------------------------------------------
        /**
         * @brief Lowers one expression node.
         *
         * @param[in] node Expression node.
         * @return Reference to the value instruction.
         */
        InstRef lower_expr(ast::Node::NIndex node);
        /**
         * @brief Lowers a literal token and assigns its default type.
         *
         * @param[in] node Literal node.
         * @param[in] negate True when unary minus applies; integer values are
         *        folded into the emitted literal.
         * @return Reference to the literal instruction.
         */
        InstRef lower_literal(ast::Node::NIndex node, bool negate = false);
        /**
         * @brief Lowers a binary or assignment operator expression.
         *
         * @param[in] node Binary node.
         * @return Reference to the result instruction.
         */
        InstRef lower_binary(ast::Node::NIndex node);
        /**
         * @brief Lowers a unary operator or address/dereference expression.
         *
         * @param[in] node Unary node.
         * @return Reference to the result instruction.
         */
        InstRef lower_unary(ast::Node::NIndex node);
        /**
         * @brief Lowers a call expression.
         *
         * @param[in] node Call node.
         * @return Reference to the call instruction.
         */
        InstRef lower_call(ast::Node::NIndex node);
        /**
         * @brief Resolves an identifier from the active scopes.
         *
         * @param[in] node Identifier node.
         * @return Reference to the slot/value, or an unresolved symbol.
         */
        InstRef lower_identifier(ast::Node::NIndex node);
        /**
         * @brief Lowers a struct literal.
         *
         * @param[in] node Struct-initializer node.
         * @return Reference to the aggregate instruction.
         */
        InstRef lower_struct_init(ast::Node::NIndex node);
        /**
         * @brief Lowers an array literal.
         *
         * @param[in] node Array-initializer node.
         * @return Reference to the aggregate instruction.
         */
        InstRef lower_array_init(ast::Node::NIndex node);
        /**
         * @brief Lowers an expression as a place, materializing a temporary
         *        when necessary.
         *
         * @param[in] node Expression node.
         * @return Reference to a place instruction.
         * @throws LoweringError When the expression is not addressable.
         */
        InstRef lower_place(ast::Node::NIndex node);
        /**
         * @brief Attempts to lower an expression as a place.
         *
         * @param[in] node Expression node.
         * @return Place reference, or an invalid reference when the expression
         *         is not addressable.
         */
        InstRef try_lower_place(ast::Node::NIndex node);
        /**
         * @brief Lowers a field projection as a place.
         *
         * @param[in] node Field-access node.
         * @return Reference to the projected place.
         */
        InstRef lower_field_place(ast::Node::NIndex node);
        /**
         * @brief Lowers an index projection as a place.
         *
         * @param[in] node Index node.
         * @return Reference to the projected place.
         */
        InstRef lower_index_place(ast::Node::NIndex node);

        // ---- typing helpers ------------------------------------------------
        /**
         * @brief Returns the interned type of an instruction.
         *
         * @param[in] ref Instruction reference.
         * @return Type index, or zero when untyped.
         */
        [[nodiscard]] uint32_t type_of(InstRef ref) const;
        /**
         * @brief Returns true when an instruction denotes a place.
         *
         * @param[in] ref Instruction reference.
         * @return True when the instruction is a typed place.
         */
        [[nodiscard]] bool is_place(InstRef ref) const;
        /**
         * @brief Records type/place metadata for an instruction.
         *
         * @param[in] ref Instruction to annotate.
         * @param[in] type Interned type index.
         * @param[in] place True when the instruction denotes a place.
         */
        void set_type(InstRef ref, uint32_t type, bool place = false);
        /**
         * @brief Assigns a target type to a literal, coercing when needed.
         *
         * @param[in] ref Literal instruction.
         * @param[in] node Literal source node.
         * @param[in] target Desired interned type.
         */
        void set_literal_type(InstRef ref, ast::Node::NIndex node,
                              uint32_t target);
        /**
         * @brief Converts a value to `target` when the types differ.
         *
         * @param[in] value Value to coerce.
         * @param[in] value_node Source node used for locations and diagnostics.
         * @param[in] target Desired interned type.
         * @param[in] src Source location for an inserted cast.
         * @return Coerced value, or the original value when no cast is needed.
         * @throws LoweringError When no valid conversion exists.
         */
        [[nodiscard]] InstRef coerce_value(InstRef value,
                                           ast::Node::NIndex value_node,
                                           uint32_t target,
                                           LazySrcLoc src);
        /**
         * @brief Coerces a condition to `bool`, inserting a null/zero test if
         *        required.
         *
         * @param[in] value Condition value.
         * @param[in] node Condition source node.
         * @return Boolean value.
         */
        [[nodiscard]] InstRef coerce_condition(InstRef value,
                                               ast::Node::NIndex node);
        /**
         * @brief Loads a place when a value is required, or returns a value
         *        unchanged.
         *
         * @param[in] value Place or value instruction.
         * @param[in] node Source node used for the inserted load.
         * @param[in] type Expected value type.
         * @return Value instruction.
         */
        [[nodiscard]] InstRef materialize_place(InstRef value,
                                                ast::Node::NIndex node,
                                                uint32_t type);
        /// @brief Returns the interned `bool` type index.
        [[nodiscard]] uint32_t bool_type();
        /// @brief Returns the target-width unsigned integer type index.
        [[nodiscard]] uint32_t usize_type();
        /// @brief Returns the interned `void` type index.
        [[nodiscard]] uint32_t void_type();
        /**
         * @brief Returns a pointer type to `pointee`.
         *
         * @param[in] pointee Interned pointee type.
         * @return Interned pointer type index.
         */
        [[nodiscard]] uint32_t pointer_type(uint32_t pointee);
        /**
         * @brief Returns cached layout information for a struct type.
         *
         * @param[in] type Interned type index.
         * @return Struct info, or `nullptr` when the type is not a lowered
         *         struct.
         */
        [[nodiscard]] const StructInfo *struct_info_for(uint32_t type) const;

        /**
         * @brief Resolves a source type annotation to an interned type.
         *
         * @param[in] type_node Type annotation node.
         * @return Interned type index.
         */
        [[nodiscard]] uint32_t resolve_type(ast::Node::NIndex type_node);
        /**
         * @brief Returns the source spelling of a type annotation.
         *
         * @param[in] type_node Type annotation node.
         * @return Type spelling.
         */
        [[nodiscard]] std::string type_name(ast::Node::NIndex type_node) const;
        /**
         * @brief Emits a block instruction and attaches CFG metadata.
         *
         * @param[in] body Instructions contained in the block.
         * @param[in] node Source node that produced the block.
         * @param[in] terminator Exit kind for the block.
         * @return Reference to the block instruction.
         */
        [[nodiscard]] InstRef make_block(std::vector<InstRef> body,
                                         ast::Node::NIndex node,
                                         TerminatorKind terminator =
                                             TerminatorKind::None);

        /**
         * @brief Builds a lazy source location for an AST node.
         *
         * @param[in] node AST node.
         * @return Lazy location; `Unneeded` when the node has no valid span.
         */
        [[nodiscard]] LazySrcLoc src_loc(ast::Node::NIndex node) const;
        /**
         * @brief Resolves an identifier node to its local slot.
         *
         * @param[in] ident_node Identifier node.
         * @return Slot reference, or an unresolved symbol reference.
         */
        [[nodiscard]] InstRef get_var(ast::Node::NIndex ident_node) const;
        /**
         * @brief Looks up a name in the active scopes.
         *
         * @param[in] name Identifier spelling.
         * @return Slot reference, or an invalid reference when not bound.
         */
        [[nodiscard]] InstRef lookup_var(std::string_view name) const;
        /**
         * @brief Emits a resolved or unresolved symbol reference.
         *
         * @param[in] name Symbol spelling.
         * @param[in] type Interned result type.
         * @param[in] src Source location.
         * @return Reference to the emitted symbol reference.
         */
        [[nodiscard]] InstRef symbol_ref(std::string_view name, uint32_t type,
                                         LazySrcLoc src);

        const ast::AST &ast_;                                 ///< Parsed source being lowered.
        CIR &cir_;                                            ///< Destination representation.
        Builder builder_;                                     ///< Emission helper bound to `cir_`.
        support::InternPool *pool_ = nullptr;                 ///< Optional canonical symbol pool.
        std::vector<Scope> scopes_;                           ///< Lexical scopes, innermost last.
        std::vector<LoopContext> loops_;                      ///< Active loops, innermost last.
        std::unordered_map<std::string, uint32_t> fn_types_;  ///< Function type cache.
        std::unordered_map<std::string, StructInfo> structs_; ///< Struct layout cache.
        uint32_t current_return_type_ = 0;                    ///< Return type of the active function.
        bool current_fn_returns_value_ = false;               ///< True when a return value is required.
    };

} // namespace cora::cir

#endif // CORA_CIR_LOWERING_H
