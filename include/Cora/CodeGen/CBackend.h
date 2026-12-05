#ifndef CORA_CODEGEN_CBACKEND_H
#define CORA_CODEGEN_CBACKEND_H

#include <Cora\AIR\AIR.h>
#include <Cora\CIR\CIR.h>
#include <Cora\Support\SourceManager.h>
#include <string>

namespace cora::codegen
{
    class CBackend final
    {
    public:
        [[nodiscard]] std::string generate(const cir::CIR &module,
                                           const air::AIRModule &air) const;
        [[nodiscard]] std::string generate(
            const cir::CIR &module, const air::AIRModule &air,
            const core::SourceManager &sources) const;
        [[nodiscard]] std::string generateHeader(
            const cir::CIR &module, const air::AIRModule &air) const;

    private:
        [[nodiscard]] std::string generate(
            const cir::CIR &module, const air::AIRModule &air,
            const core::SourceManager *sources) const;
    };
} // namespace cora::codegen

#endif
