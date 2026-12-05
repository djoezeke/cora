#ifndef CORA_FRONTEND_LOWER_H
#define CORA_FRONTEND_LOWER_H

#include <Cora/AST/AST.h>
#include <Cora/CIR/CIR.h>

#include <cstdint>
#include <string>
#include <vector>

namespace cora::frontend
{

    /// One parsed source file participating in a compilation.
    struct SourceUnit
    {
        const ast::AST *ast = nullptr;
        std::string path;
        std::string module_name;
        std::uint32_t file_id = 0;
    };

    struct LowerResult
    {
        cir::CIR cir;
        std::vector<std::string> errors;

        [[nodiscard]] bool ok() const noexcept { return errors.empty(); }
    };

    /// Lower one or more parsed ASTs into a single CIR program.
    ///
    /// All function signatures are collected before any body is lowered so
    /// calls can be typed regardless of declaration order or module order.
    [[nodiscard]] LowerResult lower(const std::vector<SourceUnit> &units);

} // namespace cora::frontend

#endif // CORA_FRONTEND_LOWER_H
