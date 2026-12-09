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
    class InternPool;
}

namespace cora::cir
{

    class LoweringError : public std::runtime_error
    {
    public:
        using std::runtime_error::runtime_error;
    };

    class Lowerer
    {
    public:
        /// When `pool` is provided, top-level symbols are emitted as resolved
        /// `symbol_ref` instructions carrying canonical `SymbolId`s.
        Lowerer(const ast::AST &ast, CIR &cir,
                support::InternPool *pool = nullptr);

        /// Lower every supported top-level declaration into CIR.
        void lower();

    private:
        using Scope = std::unordered_map<std::string, InstRef>;

        /// Break/continue sites are patched once the loop exit/header exists.
        struct LoopContext
        {
            std::vector<InstRef> break_sites;
            std::vector<InstRef> continue_sites;
        };

        struct StructInfo
        {
            uint32_t type_id = 0;
            std::vector<std::string> field_names;
            std::vector<uint32_t> field_types;
            std::unordered_map<std::string, uint32_t> field_index;
            std::unordered_map<std::string, uint32_t> methods;
        };

        // ---- declarations ------------------------------------------------
        void register_struct(ast::Node::NIndex node);
        void emit_struct(ast::Node::NIndex node);
        uint32_t build_function_type(ast::Node::NIndex fn_node);
        void lower_fn_decl(ast::Node::NIndex fn_node, uint32_t fn_type);

        // ---- statements ---------------------------------------------------
        InstRef lower_stmt(ast::Node::NIndex node);
        InstRef lower_block(ast::Node::NIndex node);
        InstRef lower_body(ast::Node::NIndex node);
        InstRef lower_let(ast::Node::NIndex node);
        InstRef lower_assign(ast::Node::NIndex node);
        InstRef lower_if(ast::Node::NIndex node);
        InstRef lower_while(ast::Node::NIndex node);
        InstRef lower_for(ast::Node::NIndex node);
        InstRef lower_for_range(ast::Node::NIndex node);
        InstRef lower_return(ast::Node::NIndex node);
        InstRef lower_break(ast::Node::NIndex node);
        InstRef lower_continue(ast::Node::NIndex node);
        InstRef lower_defer(ast::Node::NIndex node);

        // ---- expressions ---------------------------------------------------
        InstRef lower_expr(ast::Node::NIndex node);
        InstRef lower_literal(ast::Node::NIndex node);
        InstRef lower_binary(ast::Node::NIndex node);
        InstRef lower_unary(ast::Node::NIndex node);
        InstRef lower_call(ast::Node::NIndex node);
        InstRef lower_identifier(ast::Node::NIndex node);
        InstRef lower_struct_init(ast::Node::NIndex node);
        InstRef lower_array_init(ast::Node::NIndex node);
        InstRef lower_place(ast::Node::NIndex node);
        InstRef try_lower_place(ast::Node::NIndex node);
        InstRef lower_field_place(ast::Node::NIndex node);
        InstRef lower_index_place(ast::Node::NIndex node);

        // ---- typing helpers ------------------------------------------------
        [[nodiscard]] uint32_t type_of(InstRef ref) const;
        [[nodiscard]] bool is_place(InstRef ref) const;
        void set_type(InstRef ref, uint32_t type, bool place = false);
        void set_literal_type(InstRef ref, ast::Node::NIndex node,
                              uint32_t target);
        [[nodiscard]] InstRef coerce_value(InstRef value,
                                           ast::Node::NIndex value_node,
                                           uint32_t target,
                                           LazySrcLoc src);
        [[nodiscard]] InstRef coerce_condition(InstRef value,
                                               ast::Node::NIndex node);
        [[nodiscard]] InstRef materialize_place(InstRef value,
                                                ast::Node::NIndex node,
                                                uint32_t type);
        [[nodiscard]] uint32_t bool_type();
        [[nodiscard]] uint32_t usize_type();
        [[nodiscard]] uint32_t void_type();
        [[nodiscard]] uint32_t pointer_type(uint32_t pointee);
        [[nodiscard]] const StructInfo *struct_info_for(uint32_t type) const;

        [[nodiscard]] uint32_t resolve_type(ast::Node::NIndex type_node);
        [[nodiscard]] std::string type_name(ast::Node::NIndex type_node) const;
        [[nodiscard]] InstRef make_block(std::vector<InstRef> body,
                                         ast::Node::NIndex node,
                                         TerminatorKind terminator =
                                             TerminatorKind::None);

        [[nodiscard]] LazySrcLoc src_loc(ast::Node::NIndex node) const;
        [[nodiscard]] InstRef get_var(ast::Node::NIndex ident_node) const;
        [[nodiscard]] InstRef lookup_var(std::string_view name) const;
        [[nodiscard]] InstRef symbol_ref(std::string_view name, uint32_t type,
                                         LazySrcLoc src);

        const ast::AST &ast_;
        CIR &cir_;
        Builder builder_;
        support::InternPool *pool_ = nullptr;
        std::vector<Scope> scopes_;
        std::vector<LoopContext> loops_;
        std::unordered_map<std::string, uint32_t> fn_types_;
        std::unordered_map<std::string, StructInfo> structs_;
        uint32_t current_return_type_ = 0;
        bool current_fn_returns_value_ = false;
    };

} // namespace cora::cir

#endif // CORA_CIR_LOWERING_H
