/**
 * @file TypePass.h
 * @brief Declares the type and declaration resolution pass.
 */
#ifndef CORA_SEMA_TYPE_PASS_H
#define CORA_SEMA_TYPE_PASS_H

#include "Internal.h"

namespace cora::sema {

/// @brief Resolves declared types, function signatures, and globals.
class TypeResolutionPass {
   public:
    explicit TypeResolutionPass(Analyzer& analyzer) : m_a(analyzer) {}

    /// @brief Resolves every declaration and freezes struct field defaults.
    void run();

    /// @brief Resolves a type, signature, or global; false on failure.
    bool resolve(std::uint32_t decl, const Pos& from);
    /// @brief Resolves a type written in `ctx`.
    TypeId resolveType(const Ctx& ctx, cir::Ref ref,
                       bool allow_unsized = false);
    /// @brief Returns the built-in type named `name`, or 0.
    [[nodiscard]] TypeId builtinType(std::string_view name) const;
    /// @brief Returns the field defaults of a struct, evaluating them.
    const std::vector<ValueId>* structDefaults(TypeId type, const Pos& from);
    /// @brief Returns a zero value of `type`, or 0 when there is none.
    ValueId zeroValue(TypeId type);
    /// @brief Returns the declaration index of a struct type, or `c_no_id`.
    [[nodiscard]] std::uint32_t structDecl(TypeId type) const;

   private:
    void resolveDeclarations();
    bool resolveStruct(std::uint32_t decl);
    bool resolveAlias(std::uint32_t decl);
    bool resolveFunction(std::uint32_t decl);
    bool resolveGlobal(std::uint32_t decl);
    [[nodiscard]] bool containsByValue(TypeId type, TypeId target,
                                       int depth) const;

    Analyzer& m_a;
};

}  // namespace cora::sema

#endif  // CORA_SEMA_TYPE_PASS_H
