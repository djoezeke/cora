/**
 * @file NamePass.h
 * @brief Declares the name and symbol resolution pass.
 */
#ifndef CORA_SEMA_NAME_PASS_H
#define CORA_SEMA_NAME_PASS_H

#include "Internal.h"

namespace cora::sema {

/// @brief Resolution state of one CIR name reference.
struct NameBinding {
    enum class Kind : std::uint8_t {
        Unresolved,  ///< Not a statically resolvable reference.
        Entity,      ///< Resolved to a declaration, module, or builtin.
        Error,       ///< Already diagnosed; do not report again.
    };

    Kind kind = Kind::Unresolved;
    Entity entity;
};

/// @brief Resolves top-level names and local declarations before typing.
///
/// The pass answers two questions once and stores the answers: which
/// declaration an identifier refers to, and whether a local name was already
/// declared in the same lexical scope. Later passes consume these bindings
/// instead of looking names up again.
class NameResolutionPass {
   public:
    explicit NameResolutionPass(Analyzer& analyzer) : m_a(analyzer) {}

    /// @brief Resolves declaration references, visibility, and local
    ///        redefinitions in every chunk.
    void run();

    /// @brief Resolves static member paths (`module::name`, `Type::name`)
    ///        after type declarations have been resolved.
    void resolveStaticMembers();

    [[nodiscard]] Entity lookup(std::uint32_t module,
                                std::string_view path) const;
    [[nodiscard]] Entity lookupIn(std::uint32_t from, std::uint32_t module,
                                  std::string_view name) const;
    [[nodiscard]] Entity lookupMember(TypeId type,
                                      std::string_view name) const;
    [[nodiscard]] std::uint32_t findKey(std::uint32_t module,
                                        std::string_view key) const;

    /// @brief Returns the stored binding for `ref`, or null when the pass
    ///        did not classify it as a static reference.
    [[nodiscard]] const NameBinding* binding(const Ctx& ctx,
                                             cir::Ref ref) const;

   private:
    [[nodiscard]] std::unordered_map<cir::Ref, NameBinding>& mapFor(
        const Ctx& ctx);
    void resolveDeclRefs(const Ctx& ctx);
    void checkLocalRedefinitions(const Ctx& ctx);
    void resolveStaticMembers(const Ctx& ctx);
    NameBinding resolveStatic(const Ctx& ctx, cir::Ref ref);

    Analyzer& m_a;
    std::vector<std::vector<std::unordered_map<cir::Ref, NameBinding>>>
        m_bindings;
};

}  // namespace cora::sema

#endif  // CORA_SEMA_NAME_PASS_H
