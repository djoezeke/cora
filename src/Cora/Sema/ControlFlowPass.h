/**
 * @file ControlFlowPass.h
 * @brief Declares the control-flow analysis pass.
 */
#ifndef CORA_SEMA_CONTROL_FLOW_PASS_H
#define CORA_SEMA_CONTROL_FLOW_PASS_H

#include "Internal.h"

namespace cora::sema {

/// @brief Checks return coverage and reports unreachable code.
class ControlFlowPass {
   public:
    explicit ControlFlowPass(Analyzer& analyzer) : m_a(analyzer) {}

    /// @brief Analyzes the CFG of one checked function body.
    void run(std::uint32_t decl, const Ctx& ctx, CheckedBody& checked);

   private:
    Analyzer& m_a;
};

}  // namespace cora::sema

#endif  // CORA_SEMA_CONTROL_FLOW_PASS_H
