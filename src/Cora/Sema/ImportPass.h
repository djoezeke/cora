/**
 * @file ImportPass.h
 * @brief Declares the module/import resolution pass.
 */
#ifndef CORA_SEMA_IMPORT_PASS_H
#define CORA_SEMA_IMPORT_PASS_H

#include "Internal.h"

namespace cora::sema {

/// @brief Binds each source import to a target module.
class ImportResolutionPass {
   public:
    explicit ImportResolutionPass(Analyzer& analyzer) : m_a(analyzer) {}

    /// @brief Resolves every import and reports unresolved ones.
    void run();

   private:
    Analyzer& m_a;
};

}  // namespace cora::sema

#endif  // CORA_SEMA_IMPORT_PASS_H
