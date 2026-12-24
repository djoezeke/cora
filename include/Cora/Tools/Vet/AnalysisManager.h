/**
 * @file AnalysisManager.h
 * @brief Rule selection, cache lookup, and tiered pass scheduling.
 */
#ifndef CORA_TOOLS_VET_ANALYSIS_MANAGER_H
#define CORA_TOOLS_VET_ANALYSIS_MANAGER_H

#include <Cora/Tools/Vet/AnalysisConfig.h>
#include <Cora/Tools/Vet/AnalysisDatabase.h>
#include <Cora/Tools/Vet/AnalysisRegistry.h>
#include <Cora/Tools/Vet/AnalysisSession.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace cora::vet {

/// @brief An active rule plus its effective severity for this session.
struct SelectedRule {
    const AnalysisRule* rule = nullptr;
    RuleMetadata metadata;
    Severity severity = Severity::Warning;
};

/// @brief Scheduled Tier 1 work for one source file.
struct FileAnalysisTask {
    const SessionFile* file = nullptr;
    AnalysisKey cache_key{};
    bool cache_hit = false;
    std::vector<Finding> cached_findings;
    std::vector<SelectedRule> rules;
};

/// @brief Scheduled Tier 2 work for one top-level navigation declaration.
struct NavAnalysisTask {
    NavIndex nav = INVALID_NAV;
    AnalysisKey cache_key{};
    bool cache_hit = false;
    std::vector<Finding> cached_findings;
    std::vector<SelectedRule> rules;
};

/// @brief Scheduled Tier 3 work for one analyzed AIR function.
struct AirFunctionTask {
    NavIndex nav = INVALID_NAV;
    std::uint32_t function_index = 0;
    AnalysisKey cache_key{};
    bool cache_hit = false;
    std::vector<Finding> cached_findings;
    std::vector<SelectedRule> rules;
};

/// @brief Dependency-ordered execution plan built from a session.
struct AnalysisPlan {
    std::vector<FileAnalysisTask> files;
    std::vector<NavAnalysisTask> navs;
    std::vector<AirFunctionTask> air_functions;

    [[nodiscard]] bool empty() const noexcept {
        return files.empty() && navs.empty() && air_functions.empty();
    }
    [[nodiscard]] std::size_t total_tasks() const noexcept {
        return files.size() + navs.size() + air_functions.size();
    }
};

/// @brief Selects active rules, probes the database, and builds a plan.
class AnalysisManager {
   public:
    AnalysisManager(const AnalysisRegistry& registry,
                    const AnalysisConfig& config,
                    AnalysisDatabase& database);

    /// @brief Returns all enabled rules for `tier`.
    [[nodiscard]] std::vector<SelectedRule> active_rules(RuleTier tier) const;

    /// @brief Returns all enabled rules across every tier.
    [[nodiscard]] std::vector<SelectedRule> active_rules() const;

    /// @brief Builds a pass cache signature for `tier` and active rules.
    [[nodiscard]] static std::string pass_signature(
        RuleTier tier, const std::vector<SelectedRule>& rules);

    /// @brief Builds a cache key for a file's source and Tier 1 rule set.
    [[nodiscard]] static AnalysisKey file_key(
        const SessionFile& file, const std::string& pass);

    /// @brief Builds a declaration-content cache key for Tier 2.
    [[nodiscard]] static AnalysisKey nav_key(const AnalysisSession& session,
                                             const NavView& nav,
                                             const std::string& pass);

    /// @brief Builds an AIR-function cache key for Tier 3.
    [[nodiscard]] static AnalysisKey air_key(const AnalysisSession& session,
                                             const NavView& nav,
                                             const air::Function& function,
                                             const std::string& pass);

    /// @brief Builds the complete tiered execution plan for `session`.
    [[nodiscard]] AnalysisPlan build_plan(const AnalysisSession& session) const;

   private:
    const AnalysisRegistry& registry_;
    const AnalysisConfig& config_;
    AnalysisDatabase& database_;
};

}  // namespace cora::vet

#endif  // CORA_TOOLS_VET_ANALYSIS_MANAGER_H
