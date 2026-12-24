/**
 * @file AnalysisRegistry.cpp
 * @brief Implements the rule catalog and category/tier lookups.
 */
#include <Cora/Tools/Vet/AnalysisRegistry.h>

#include <algorithm>

namespace cora::vet {

bool AnalysisRegistry::register_rule(std::unique_ptr<AnalysisRule> rule) {
    if (!rule) {
        return false;
    }
    const RuleMetadata info = rule->metadata();
    if (info.id.empty() || by_id_.contains(info.id)) {
        return false;
    }
    const std::string normalized = normalizeRuleId(info.id);
    if (by_normalized_.contains(normalized)) {
        return false;
    }
    const AnalysisRule* pointer = rule.get();
    rules_.push_back(std::move(rule));
    by_id_.emplace(info.id, pointer);
    by_normalized_.emplace(normalized, pointer);
    return true;
}

const AnalysisRule* AnalysisRegistry::find(std::string_view id) const {
    const auto found = by_id_.find(std::string(id));
    return found == by_id_.end() ? nullptr : found->second;
}

const AnalysisRule* AnalysisRegistry::findNormalized(
    std::string_view id) const {
    if (const AnalysisRule* exact = find(id); exact != nullptr) {
        return exact;
    }
    const auto found = by_normalized_.find(normalizeRuleId(id));
    return found == by_normalized_.end() ? nullptr : found->second;
}

std::vector<const AnalysisRule*> AnalysisRegistry::by_category(
    RuleCategory category) const {
    std::vector<const AnalysisRule*> result;
    for (const auto& rule : rules_) {
        if (rule->metadata().category == category) {
            result.push_back(rule.get());
        }
    }
    return result;
}

std::vector<const AnalysisRule*> AnalysisRegistry::by_tier(
    RuleTier tier) const {
    std::vector<const AnalysisRule*> result;
    for (const auto& rule : rules_) {
        if (rule->metadata().tier == tier) {
            result.push_back(rule.get());
        }
    }
    return result;
}

std::vector<RuleMetadata> AnalysisRegistry::metadata() const {
    std::vector<RuleMetadata> result;
    result.reserve(rules_.size());
    for (const auto& rule : rules_) {
        result.push_back(rule->metadata());
    }
    return result;
}

std::unordered_map<std::string, RuleMetadata>
AnalysisRegistry::metadata_by_id() const {
    std::unordered_map<std::string, RuleMetadata> result;
    for (const auto& rule : rules_) {
        RuleMetadata info = rule->metadata();
        result.emplace(info.id, std::move(info));
    }
    return result;
}

}  // namespace cora::vet
