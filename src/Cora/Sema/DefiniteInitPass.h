/**
 * @file DefiniteInitPass.h
 * @brief Declares the definite-initialization analysis pass.
 */
#ifndef CORA_SEMA_DEFINITE_INIT_PASS_H
#define CORA_SEMA_DEFINITE_INIT_PASS_H

#include "Internal.h"

namespace cora::sema {

/// @brief Forward must-initialize dataflow over a checked function body.
class DefiniteInitializationPass {
   public:
    explicit DefiniteInitializationPass(Analyzer& analyzer)
        : m_a(analyzer) {}

    /// @brief Reports reads of locals that are not initialized on every path.
    void run(std::uint32_t decl, const Ctx& ctx, CheckedBody& checked);

   private:
    Analyzer& m_a;
};

}  // namespace cora::sema

#endif  // CORA_SEMA_DEFINITE_INIT_PASS_H
