/**
 * @file AnalysisRule.h
 * @brief Defines the common rule interface, rule metadata, findings, and
 *        source edits used by CoraVet.
 */
#ifndef CORA_TOOLS_VET_ANALYSIS_RULE_H
#define CORA_TOOLS_VET_ANALYSIS_RULE_H

#include <Cora/AIR/AIR.h>
#include <Cora/AST/AST.h>
#include <Cora/Core/SourceLocation.h>

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace cora::vet {

/// @brief Stable identifier of an analysis rule.
using RuleId = std::string;

/// @brief Index into the session navigation table (top-level declarations).
using NavIndex = std::uint32_t;
inline constexpr NavIndex INVALID_NAV = UINT32_MAX;

/// @brief Short names for the compiler tables exposed to rules.
using Ast = ast::AST;
using Air = air::Module;
using AstNodeIndex = ast::NodeIndex;
using AstTokenIndex = ast::TokenIndex;

/// @brief Small-vector compatible storage used by findings.
///
/// CoraVet's diagnostic payloads are small; this alias keeps the public API
/// compatible with `SmallVector<T>` while using the standard container for
/// storage and predictable copy/move semantics.
template <typename T, std::size_t N = 2>
using SmallVector = std::vector<T>;

/// @brief High-level grouping used for rule selection and `--explain`.
enum class RuleCategory : std::uint8_t {
    Correctness,
    Suspicious,
    Style,
    Perf,
    Complexity,
};

/// @brief Compiler pass in which a rule runs.
enum class RuleTier : std::uint8_t {
    Ast,   ///< Tier 1: fused per-file SoA AST walk.
    Sema,  ///< Tier 2: per-declaration semantic pass.
    Air,   ///< Tier 3: per-function AIR/CFG pass.
};

/// @brief Severity override / effective diagnostic severity.
enum class Severity : std::uint8_t {
    Allow,
    Hint,
    Warning,
    Error,
};

/// @brief Whether and how a rule can repair its finding.
enum class FixAvailability : std::uint8_t {
    None,
    Safe,
    Unsafe,
};

/// @brief Half-open byte range in a source file.
struct ByteRange {
    std::uint32_t start = 0;
    std::uint32_t end = 0;

    [[nodiscard]] constexpr bool empty() const noexcept {
        return end <= start;
    }
    [[nodiscard]] constexpr std::uint32_t length() const noexcept {
        return end > start ? end - start : 0;
    }
    [[nodiscard]] constexpr bool operator==(const ByteRange& other) const noexcept {
        return start == other.start && end == other.end;
    }
    [[nodiscard]] constexpr bool operator!=(const ByteRange& other) const noexcept {
        return !(*this == other);
    }
};

/// @brief A secondary source location attached to a finding.
struct RelatedSpan {
    ByteRange span{};
    std::string message;
};

/// @brief One non-overlapping replacement proposed by a rule.
struct FixIt {
    ByteRange range{};
    std::string replacement;
    std::string message;
    FixAvailability availability = FixAvailability::Safe;
};

/// @brief Static description of one rule.
struct RuleMetadata {
    RuleId id;
    RuleCategory category = RuleCategory::Correctness;
    RuleTier tier = RuleTier::Ast;
    Severity default_severity = Severity::Warning;
    FixAvailability fix_availability = FixAvailability::None;
    std::string summary;
    std::string explanation;
};

/// @brief Diagnostic produced by a rule.
struct Finding {
    RuleId rule_id;
    core::FileID file_id = core::INVALID_FILE_ID;
    ByteRange primary_span{};
    std::string message;
    SmallVector<RelatedSpan> notes;
    SmallVector<FixIt> fixits;
};

/// @brief Bitmask of AST node tags a Tier 1 rule wants to inspect.
using NodeInterestMask = std::uint64_t;

/// @brief Returns the mask bit corresponding to `tag`.
[[nodiscard]] constexpr NodeInterestMask nodeTagBit(ast::Node::Tag tag) noexcept {
    const auto index = static_cast<unsigned>(tag);
    return index < 64 ? (NodeInterestMask{1} << index) : 0;
}

/// @brief Builds a mask from a list of node tags.
[[nodiscard]] inline NodeInterestMask nodeInterest(
    std::initializer_list<ast::Node::Tag> tags) noexcept {
    NodeInterestMask mask = 0;
    for (const ast::Node::Tag tag : tags) {
        mask |= nodeTagBit(tag);
    }
    return mask;
}

/// @brief Normalizes a rule identifier for comparisons and suppression maps.
[[nodiscard]] inline std::string normalizeRuleId(std::string_view raw) {
    while (!raw.empty() && (raw.front() == ' ' || raw.front() == '\t')) {
        raw.remove_prefix(1);
    }
    while (!raw.empty() && (raw.back() == ' ' || raw.back() == '\t')) {
        raw.remove_suffix(1);
    }
    for (const std::string_view prefix : {"clippy::", "cora::", "vet::", "go::"}) {
        if (raw.size() >= prefix.size() && raw.substr(0, prefix.size()) == prefix) {
            raw.remove_prefix(prefix.size());
            break;
        }
    }
    std::string result;
    result.reserve(raw.size());
    for (const char ch : raw) {
        if (ch == '_') {
            result.push_back('-');
        } else {
            result.push_back(static_cast<char>(
                std::tolower(static_cast<unsigned char>(ch))));
        }
    }
    return result;
}

[[nodiscard]] inline const char* severityName(Severity severity) noexcept {
    switch (severity) {
        case Severity::Allow:
            return "allow";
        case Severity::Hint:
            return "hint";
        case Severity::Warning:
            return "warning";
        case Severity::Error:
            return "error";
    }
    return "warning";
}

[[nodiscard]] inline const char* categoryName(RuleCategory category) noexcept {
    switch (category) {
        case RuleCategory::Correctness:
            return "correctness";
        case RuleCategory::Suspicious:
            return "suspicious";
        case RuleCategory::Style:
            return "style";
        case RuleCategory::Perf:
            return "performance";
        case RuleCategory::Complexity:
            return "complexity";
    }
    return "style";
}

[[nodiscard]] inline const char* tierName(RuleTier tier) noexcept {
    switch (tier) {
        case RuleTier::Ast:
            return "ast";
        case RuleTier::Sema:
            return "sema";
        case RuleTier::Air:
            return "air";
    }
    return "ast";
}

[[nodiscard]] inline const char* fixAvailabilityName(
    FixAvailability availability) noexcept {
    switch (availability) {
        case FixAvailability::None:
            return "none";
        case FixAvailability::Safe:
            return "safe";
        case FixAvailability::Unsafe:
            return "unsafe";
    }
    return "none";
}

[[nodiscard]] inline std::optional<Severity> parseSeverity(
    std::string_view text) {
    std::string lower;
    lower.reserve(text.size());
    for (const char ch : text) {
        lower.push_back(static_cast<char>(
            std::tolower(static_cast<unsigned char>(ch))));
    }
    if (lower == "allow" || lower == "off" || lower == "none") {
        return Severity::Allow;
    }
    if (lower == "hint" || lower == "note") {
        return Severity::Hint;
    }
    if (lower == "warn" || lower == "warning") {
        return Severity::Warning;
    }
    if (lower == "deny" || lower == "error" || lower == "forbid") {
        return Severity::Error;
    }
    return std::nullopt;
}

class AnalysisContext;

/// @brief Stateless rule interface shared safely by all worker threads.
class AnalysisRule {
   public:
    virtual ~AnalysisRule() = default;

    /// @brief Returns this rule's immutable metadata.
    [[nodiscard]] virtual RuleMetadata metadata() const = 0;

    /// @brief Returns the AST node tags inspected by `run_ast`.
    [[nodiscard]] virtual NodeInterestMask node_interest_mask() const noexcept {
        return 0;
    }

    /// @brief Tier 1 hook called once per interested AST node.
    virtual void run_ast(AnalysisContext& /*context*/,
                         ast::NodeIndex /*node*/) const {}

    /// @brief Tier 2 hook called once per top-level navigation declaration.
    virtual void run_sema(AnalysisContext& /*context*/,
                          NavIndex /*nav*/) const {}

    /// @brief Tier 3 hook called once per non-extern AIR function.
    virtual void run_air(AnalysisContext& /*context*/, NavIndex /*nav*/,
                         const Air& /*air*/) const {}
};

/// @brief Helper attaching `file_id` and the rule id to a finding.
[[nodiscard]] inline Finding makeFinding(std::string_view rule_id,
                                         core::FileID file_id,
                                         ByteRange span,
                                         std::string message) {
    Finding finding;
    finding.rule_id = std::string(rule_id);
    finding.file_id = file_id;
    finding.primary_span = span;
    finding.message = std::move(message);
    return finding;
}

}  // namespace cora::vet

#endif  // CORA_TOOLS_VET_ANALYSIS_RULE_H
