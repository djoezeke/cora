/**
 * @file CollectPass.h
 * @brief Declares the declaration collection pass.
 */
#ifndef CORA_SEMA_COLLECT_PASS_H
#define CORA_SEMA_COLLECT_PASS_H

#include "Internal.h"

namespace cora::sema {

/// @brief Registers top-level declarations and reserves AIR entity slots.
class DeclarationCollectionPass {
   public:
    explicit DeclarationCollectionPass(Analyzer& analyzer)
        : m_a(analyzer) {}

    /// @brief Collects declarations, merges forward declarations, and checks
    ///        top-level redefinitions.
    void run();

   private:
    void registerDecls(std::uint32_t module);
    [[nodiscard]] std::string receiverOwner(const cir::Chunk& chunk) const;

    Analyzer& m_a;
};

}  // namespace cora::sema

#endif  // CORA_SEMA_COLLECT_PASS_H
