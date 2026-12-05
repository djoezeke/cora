#ifndef CORA_CODEGEN_LLVMBACKEND_H
#define CORA_CODEGEN_LLVMBACKEND_H

#include <Cora/AIR/CFG.h>
#include <Cora/CIR/CIR.h>

#include <string>

namespace cora::codegen
{
    /// Emits portable textual LLVM IR directly from verified CFG AIR.
    ///
    /// The backend deliberately has no link-time dependency on LLVM. Any
    /// compatible LLVM toolchain can consume the produced `.ll` file.
    class LLVMBackend final
    {
    public:
        [[nodiscard]] std::string generate(const cir::CIR &module,
                                           const air::CfgModule &cfg) const;
    };
} // namespace cora::codegen

#endif // CORA_CODEGEN_LLVMBACKEND_H
