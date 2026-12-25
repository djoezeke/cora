/**
 * @file TypeCheckPass.h
 * @brief Declares the function-body type-checking pass.
 */
#ifndef CORA_SEMA_TYPE_CHECK_PASS_H
#define CORA_SEMA_TYPE_CHECK_PASS_H

#include "Internal.h"

namespace cora::sema {

/// @brief Checks one function body and produces an unpruned checked CFG.
class TypeCheckPass {
   public:
    explicit TypeCheckPass(Analyzer& analyzer) : m_a(analyzer) {}

    /// @brief Checks `decl` into `out`; returns false on a type error.
    bool run(std::uint32_t decl, const Ctx& ctx, CheckedBody& out);

   private:
    Analyzer& m_a;
};

}  // namespace cora::sema

#endif  // CORA_SEMA_TYPE_CHECK_PASS_H
