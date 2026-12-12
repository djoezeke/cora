#pragma once

#include <Cora/AST/AST.h>
#include <Cora/CIR/CIR.h>
#include <Cora/Support/InternPool.h>

#include <stdexcept>
#include <string>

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
        Lowerer(const ast::AST &ast, CIR &cir, support::InternPool *pool = nullptr);
        void lower();

    private:
        const ast::AST &ast_;
        CIR &cir_;
        support::InternPool *pool_ = nullptr;
    };
} // namespace cora::cir
