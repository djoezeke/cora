/**
 * @file AirBuildPass.h
 * @brief Declares the AIR construction pass.
 */
#ifndef CORA_SEMA_AIR_BUILD_PASS_H
#define CORA_SEMA_AIR_BUILD_PASS_H

#include "Internal.h"

namespace cora::sema {

/// @brief Finalizes a validated CFG into the module's AIR output.
class AirConstructionPass {
   public:
    explicit AirConstructionPass(Analyzer& analyzer) : m_a(analyzer) {}

    /// @brief Prunes unreachable blocks and installs the final AIR body.
    void run(std::uint32_t decl, CheckedBody& checked);

    /// @brief Finalizes a raw CFG by dropping unreachable blocks.
    [[nodiscard]] static air::Body finalizeBody(air::Body raw);

   private:
    Analyzer& m_a;
};

}  // namespace cora::sema

#endif  // CORA_SEMA_AIR_BUILD_PASS_H
