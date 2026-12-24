/**
 * @file AnalysisReporter.h
 * @brief Suppression filtering, deterministic sorting, compiler diagnostic
 *        conversion, and human/JSON/SARIF rendering.
 */
#ifndef CORA_TOOLS_VET_ANALYSIS_REPORTER_H
#define CORA_TOOLS_VET_ANALYSIS_REPORTER_H

#include <Cora/Core/Diagnostic.h>
#include <Cora/Core/DiagnosticEngine.h>
#include <Cora/Core/DiagnosticConfig.h>
#include <Cora/Core/SourceManager.h>
#include <Cora/Tools/Vet/AnalysisConfig.h>
#include <Cora/Tools/Vet/AnalysisRegistry.h>
#include <Cora/Tools/Vet/AnalysisRule.h>
#include <Cora/Tools/Vet/FixItEngine.h>
#include <Cora/Tools/Vet/LintSuppression.h>

#include <cstddef>
#include <iosfwd>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace cora::vet {

/// @brief Output formats supported by `AnalysisReporter`.
enum class ReportFormat : std::uint8_t {
    Human,
    Json,
    Sarif,
};

/// @brief Options controlling report rendering.
struct ReportOptions {
    bool color = false;
    bool show_fixits = true;
    bool unused_suppressions = false;
    bool include_notes = true;
};

/// @brief Filters, sorts, converts, and renders CoraVet findings.
class AnalysisReporter {
   public:
    AnalysisReporter(const AnalysisRegistry& registry,
                     const AnalysisConfig& config,
                     const core::SourceManager& sources);
    AnalysisReporter(const AnalysisConfig& config,
                     const core::SourceManager& sources);

    /// @brief Deduplicates, applies suppressions, and sorts findings.
    ///
    /// Suppression comments are parsed lazily only for files that produced at
    /// least one raw finding.
    [[nodiscard]] std::vector<Finding> process(
        std::span<const Finding> raw_findings) const;

    /// @brief Alias for `process`.
    [[nodiscard]] std::vector<Finding> filterAndSort(
        std::span<const Finding> raw_findings) const {
        return process(raw_findings);
    }

    /// @brief Returns the effective configured severity for a finding.
    [[nodiscard]] Severity severityOf(const Finding& finding) const;

    /// @brief Converts findings to compiler diagnostic values.
    [[nodiscard]] std::vector<diag::Diagnostic> toDiagnostics(
        std::span<const Finding> findings) const;

    /// @brief Reports findings through a compiler DiagnosticEngine.
    void reportToEngine(std::span<const Finding> findings,
                        diag::DiagnosticEngine& engine) const;

    /// @brief Renders sorted findings in human, JSON, or SARIF format.
    void render(std::span<const Finding> findings, ReportFormat format,
                std::ostream& out, ReportOptions options = {}) const;
    void renderHuman(std::span<const Finding> findings, std::ostream& out,
                     ReportOptions options = {}) const;
    void renderJson(std::span<const Finding> findings, std::ostream& out,
                    ReportOptions options = {}) const;
    void renderSarif(std::span<const Finding> findings, std::ostream& out,
                     ReportOptions options = {}) const;

    /// @brief Collects all fix-its from findings grouped by file.
    [[nodiscard]] std::vector<FixIt> fixitsFor(
        std::span<const Finding> findings, core::FileID file_id) const;

    /// @brief Applies safe/unsafe fixes for `findings` via `FixItEngine`.
    ///
    /// Applies edits per file and writes unified diffs to `diff_out` when
    /// `dry_run` is true.
    [[nodiscard]] bool applyFixes(
        std::span<const Finding> findings, FixMode mode, bool dry_run,
        std::ostream* diff_out = nullptr,
        std::ostream* error_out = nullptr) const;

   private:
    const AnalysisRegistry* registry_ = nullptr;
    const AnalysisConfig* config_ = nullptr;
    const core::SourceManager* sources_ = nullptr;
    AnalysisConfig fallback_config_;
    mutable AnalysisRegistry empty_registry_;

    [[nodiscard]] Severity defaultSeverity(std::string_view rule_id) const;
};

}  // namespace cora::vet

#endif  // CORA_TOOLS_VET_ANALYSIS_REPORTER_H
