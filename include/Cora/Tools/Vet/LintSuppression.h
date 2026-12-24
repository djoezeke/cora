/**
 * @file LintSuppression.h
 * @brief Lazy parser for `// cora-vet: ignore[...]` and `ignore-file`
 *        directives.
 */
#ifndef CORA_TOOLS_VET_LINT_SUPPRESSION_H
#define CORA_TOOLS_VET_LINT_SUPPRESSION_H

#include <Cora/Tools/Vet/AnalysisRule.h>

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace cora::vet {

/// @brief One parsed suppression directive.
struct SuppressionDirective {
    std::uint32_t start_offset = 0;  ///< Byte offset of the directive comment.
    std::uint32_t end_offset = 0;    ///< One past the comment.
    std::uint32_t line = 0;          ///< One-based line of the directive.
    bool standalone = false;         ///< Only whitespace precedes the comment.
    bool file_wide = false;          ///< `ignore-file` directive.
    std::vector<std::string> rules;  ///< Empty means every rule.
    mutable bool used = false;       ///< Set when a finding matched.

    [[nodiscard]] bool matches(std::string_view rule_id) const;
};

/// @brief Parsed suppression map for one source file.
class LintSuppression {
   public:
    LintSuppression() = default;

    /// @brief Parses comments and directives from `source`.
    [[nodiscard]] static LintSuppression parse(std::string_view source);

    /// @brief Returns true when `rule_id` at `offset`/`line` is suppressed.
    ///
    /// Matching directives are marked used unless `mark_used` is false.
    [[nodiscard]] bool is_suppressed(std::string_view rule_id,
                                     std::uint32_t offset,
                                     std::uint32_t line,
                                     bool mark_used = true) const;

    /// @brief Returns every parsed directive.
    [[nodiscard]] const std::vector<SuppressionDirective>& directives()
        const noexcept {
        return directives_;
    }
    [[nodiscard]] std::vector<SuppressionDirective>& directives() noexcept {
        return directives_;
    }
    [[nodiscard]] bool empty() const noexcept { return directives_.empty(); }

    /// @brief Returns directives that never suppressed a finding.
    [[nodiscard]] std::vector<const SuppressionDirective*> unused() const;

    /// @brief Returns the 1-based line for a byte offset in the parsed source.
    [[nodiscard]] std::uint32_t line_at(std::uint32_t offset) const noexcept;

   private:
    std::vector<SuppressionDirective> directives_;
    std::vector<std::uint32_t> line_starts_;
};

}  // namespace cora::vet

#endif  // CORA_TOOLS_VET_LINT_SUPPRESSION_H
