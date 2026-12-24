/**
 * @file AnalysisRegistry.h
 * @brief Owns registered analysis rules and supports metadata queries.
 */
#ifndef CORA_TOOLS_VET_ANALYSIS_REGISTRY_H
#define CORA_TOOLS_VET_ANALYSIS_REGISTRY_H

#include <Cora/Tools/Vet/AnalysisRule.h>

#include <cstddef>
#include <memory>
#include <optional>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace cora::vet {

/// @brief Catalog of all available analysis rules.
class AnalysisRegistry {
   public:
    AnalysisRegistry() = default;
    AnalysisRegistry(const AnalysisRegistry&) = delete;
    AnalysisRegistry& operator=(const AnalysisRegistry&) = delete;

    /// @brief Registers a rule; duplicate ids are rejected.
    bool register_rule(std::unique_ptr<AnalysisRule> rule);

    /// @brief Constructs and registers a rule in place.
    template <typename Rule, typename... Args>
    Rule& add(Args&&... args) {
        auto owned = std::make_unique<Rule>(std::forward<Args>(args)...);
        Rule& reference = *owned;
        (void)register_rule(std::move(owned));
        return reference;
    }

    /// @brief Returns the rule with `id`, or null.
    [[nodiscard]] const AnalysisRule* find(std::string_view id) const;
    [[nodiscard]] const AnalysisRule* findNormalized(
        std::string_view id) const;

    /// @brief Returns true when a rule with `id` is registered.
    [[nodiscard]] bool contains(std::string_view id) const {
        return find(id) != nullptr;
    }

    /// @brief Returns all rules in registration order.
    [[nodiscard]] const std::vector<std::unique_ptr<AnalysisRule>>& all()
        const noexcept {
        return rules_;
    }
    [[nodiscard]] std::size_t size() const noexcept { return rules_.size(); }
    [[nodiscard]] bool empty() const noexcept { return rules_.empty(); }

    /// @brief Returns rules in one category in registration order.
    [[nodiscard]] std::vector<const AnalysisRule*> by_category(
        RuleCategory category) const;
    /// @brief Returns rules in one tier in registration order.
    [[nodiscard]] std::vector<const AnalysisRule*> by_tier(RuleTier tier) const;

    /// @brief Returns metadata for every registered rule.
    [[nodiscard]] std::vector<RuleMetadata> metadata() const;

    /// @brief Returns a copy of all rule metadata keyed by id.
    [[nodiscard]] std::unordered_map<std::string, RuleMetadata>
    metadata_by_id() const;

   private:
    std::vector<std::unique_ptr<AnalysisRule>> rules_;
    std::unordered_map<std::string, const AnalysisRule*> by_id_;
    std::unordered_map<std::string, const AnalysisRule*> by_normalized_;
};

/// @brief Registers the built-in CoraVet rule suite into `registry`.
void register_builtin_rules(AnalysisRegistry& registry);

}  // namespace cora::vet

#endif  // CORA_TOOLS_VET_ANALYSIS_REGISTRY_H
