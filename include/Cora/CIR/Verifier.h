/**
 * @file Verifier.h
 * @brief Declares structural, type, and CFG validation for CIR.
 */
#ifndef CORA_CIR_VERIFIER_H
#define CORA_CIR_VERIFIER_H

#include <Cora/CIR/CIR.h>

#include <string>

namespace cora::cir {

/**
 * @brief Validates CIR storage, instruction operands, types, and CFG edges.
 *
 * Verification runs in one pass over the instruction stream. When typed
 * metadata is present, operands and result types are checked for structural
 * compatibility; `Unknown` types are treated as compatible with any type.
 * CFG validation then checks block reachability and terminator consistency.
 */
class Verifier {
   public:
    /**
     * @brief Verifies a complete CIR container.
     *
     * @param[in] cir Representation to validate.
     * @param[out] error First failure message; cleared on success.
     * @return True when storage invariants, operands, types, and CFG are valid.
     */
    static bool verify(const CIR& cir, std::string& error);
};

}  // namespace cora::cir

#endif  // CORA_CIR_VERIFIER_H
