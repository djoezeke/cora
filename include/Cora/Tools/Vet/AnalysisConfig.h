/**
 * @file AnalysisConfig.h
 * @brief Rule selection, severity overrides, fix mode, exclusions, and the
 *        `[vet]` section of `cora.toml`.
 */
#ifndef CORA_TOOLS_VET_ANALYSIS_CONFIG_H
#define CORA_TOOLS_VET_ANALYSIS_CONFIG_H

#include <Cora/Tools/Vet/AnalysisRule.h>

#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace cora::vet {

/// @brief Automatic fix application policy.
enum class FixMode : std::uint8_t {
    None,
    Safe,
    Unsafe,
};

/// @brief Configuration and CLI/LSP overrides for one analysis session.
class AnalysisConfig {
   public:
    AnalysisConfig() = default;

    /// @brief Returns true when `rule_id` is enabled.
    [[nodiscard]] bool rule_enabled(std::string_view rule_id) const;

    /// @brief Explicitly enables or disables a rule.
    void set_rule_enabled(std::string_view rule_id, bool enabled);
    void enable_rule(std::string_view rule_id) { set_rule_enabled(rule_id, true); }
    void disable_rule(std::string_view rule_id) { set_rule_enabled(rule_id, false); }

    /// @brief Returns the effective severity for a rule.
    ///
    /// An explicit severity override wins. `Allow` disables the rule. When no
    /// override exists and `rule_enabled` was not set to false, the supplied
    /// default is returned.
    [[nodiscard]] Severity severity_for(std::string_view rule_id,
                                        Severity default_severity) const;

    /// @brief Sets a severity override for a rule or a whole group.
    void set_severity(std::string_view rule_id, Severity severity);

    /// @brief Returns true when an explicit severity override exists.
    [[nodiscard]] bool has_severity_override(std::string_view rule_id) const;

    /// @brief Returns the configured fix application mode.
    [[nodiscard]] FixMode fix_mode() const noexcept { return fix_mode_; }
    void set_fix_mode(FixMode mode) noexcept { fix_mode_ = mode; }

    /// @brief Returns true when unused suppression directives are reported.
    [[nodiscard]] bool report_unused_suppressions() const noexcept {
        return report_unused_suppressions_;
    }
    void set_report_unused_suppressions(bool value) noexcept {
        report_unused_suppressions_ = value;
    }

    /// @brief Returns whether a source path is excluded.
    [[nodiscard]] bool is_excluded(std::string_view path) const;
    void add_exclusion(std::string_view pattern);
    [[nodiscard]] const std::vector<std::string>& exclusions() const noexcept {
        return excludes_;
    }

    /// @brief Restricts/selects rule groups such as `correctness`.
    void enable_category(RuleCategory category, bool enabled);
    [[nodiscard]] std::optional<bool> category_override(
        RuleCategory category) const;

    /// @brief Maximum worker count override (0 = automatic).
    [[nodiscard]] std::size_t max_jobs() const noexcept { return max_jobs_; }
    void set_max_jobs(std::size_t jobs) noexcept { max_jobs_ = jobs; }

    /// @brief Returns the sorted list of explicitly configured rule names.
    [[nodiscard]] std::vector<std::string> configured_rules() const;

    /// @brief Parses `[vet]` TOML text and overlays it on this configuration.
    ///
    /// Unknown keys are ignored so tools can share one `cora.toml` without
    /// rejecting future options.
    [[nodiscard]] bool merge_toml(std::string_view text,
                                  std::string* error = nullptr);

    /// @brief Loads a TOML file and merges its `[vet]` section.
    [[nodiscard]] bool load_toml_file(const std::filesystem::path& path,
                                      std::string* error = nullptr);

   private:
    std::unordered_map<std::string, bool> enabled_;
    std::unordered_map<std::string, Severity> severity_;
    std::unordered_map<unsigned, bool> category_enabled_;
    std::vector<std::string> excludes_;
    FixMode fix_mode_ = FixMode::None;
    bool report_unused_suppressions_ = false;
    std::size_t max_jobs_ = 0;
};

[[nodiscard]] const char* fixModeName(FixMode mode) noexcept;

}  // namespace cora::vet

#endif  // CORA_TOOLS_VET_ANALYSIS_CONFIG_H
