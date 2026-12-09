#ifndef CORA_CIR_LOWERING_H
#define CORA_CIR_LOWERING_H

#include <Cora/AST/AST.h>
#include <Cora/CIR/Builder.h>
#include <Cora/CIR/CIR.h>

#include <span>

namespace cora::cir
{

    class Lowerer
    {
    public:
        Lowerer(const ast::AST &ast, CIR &cir);
        InstRef lower_function(const ast::Node::NIndex fn_node);

    private:
        InstRef lower_expr(ast::Node::NIndex node);
        InstRef lower_stmt(ast::Node::NIndex node);
        InstRef lower_block(std::span<const ast::Node::NIndex> stmts);
        InstRef lower_if(ast::Node::NIndex node);
        InstRef lower_while(ast::Node::NIndex node);
        // ... helper methods for each AST node tag

        const ast::AST &ast_;
        CIR &cir_;
        Builder builder_;
    };

} // namespace cora::cir

#endif // CORA_CIR_LOWERING_H