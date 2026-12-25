/**
 * @file ValidationPass.h
 * @brief Declares the semantic validation pass.
 */
#ifndef CORA_SEMA_VALIDATION_PASS_H
#define CORA_SEMA_VALIDATION_PASS_H

#include "Internal.h"

namespace cora::sema {

/// @brief Validates the analyzed function contract before AIR is committed.
class SemanticValidationPass {
   public:
    explicit SemanticValidationPass(Analyzer& analyzer) : m_a(analyzer) {}

    /// @brief Checks that `checked` is fully typed and semantically complete.
    void run(std::uint32_t decl, const Ctx& ctx, CheckedBody& checked);

   private:
    Analyzer& m_a;
};

}  // namespace cora::sema

#endif  // CORA_SEMA_VALIDATION_PASS_H
