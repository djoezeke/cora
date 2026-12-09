#ifndef CORA_CIR_LOWERING_H
#define CORA_CIR_LOWERING_H

#include <Cora/AST/AST.h>
#include <Cora/CIR/Builder.h>
#include <Cora/CIR/CIR.h>

#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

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
        Lowerer(const ast::AST &ast, CIR &cir);

        /// Lower top-level function declarations into CIR.
        void lower();

    private:
        using Scope = std::unordered_map<std::string, InstRef>;

        void lower_fn_decl(ast::Node::NIndex fn_node);
        InstRef lower_stmt(ast::Node::NIndex node);
        InstRef lower_block(ast::Node::NIndex node);
        InstRef lower_body(ast::Node::NIndex node);
        InstRef lower_let(ast::Node::NIndex node);
        InstRef lower_assign(ast::Node::NIndex node);
        InstRef lower_if(ast::Node::NIndex node);
        InstRef lower_for(ast::Node::NIndex node);
        InstRef lower_return(ast::Node::NIndex node);

        InstRef lower_expr(ast::Node::NIndex node);
        InstRef lower_literal(ast::Node::NIndex node);
        InstRef lower_binary(ast::Node::NIndex node);
        InstRef lower_unary(ast::Node::NIndex node);
        InstRef lower_call(ast::Node::NIndex node);
        InstRef lower_identifier(ast::Node::NIndex node);
        InstRef lower_place(ast::Node::NIndex node);

        [[nodiscard]] LazySrcLoc src_loc(ast::Node::NIndex node) const;
        [[nodiscard]] InstRef get_var(ast::Node::NIndex ident_node) const;
        [[nodiscard]] InstRef lookup_var(std::string_view name) const;
        [[nodiscard]] std::string_view type_name(ast::Node::NIndex type_node) const;

        const ast::AST &ast_;
        CIR &cir_;
        Builder builder_;
        std::vector<Scope> scopes_;
    };

} // namespace cora::cir

#endif // CORA_CIR_LOWERING_H
