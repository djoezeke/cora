/**
 * @file FixItEngine.h
 * @brief Conflict-free byte-range edit validation, file application, and
 *        unified-diff generation.
 */
#ifndef CORA_TOOLS_VET_FIX_IT_ENGINE_H
#define CORA_TOOLS_VET_FIX_IT_ENGINE_H

#include <Cora/Tools/Vet/AnalysisConfig.h>
#include <Cora/Tools/Vet/AnalysisRule.h>

#include <cstddef>
#include <filesystem>
#include <iosfwd>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace cora::vet {

/// @brief Outcome of validating/applying a set of fix-it edits.
struct FixApplyResult {
    bool success = false;
    std::string text;
    std::vector<std::string> errors;
    std::size_t applied = 0;
};

/// @brief Validates and applies non-overlapping source edits.
class FixItEngine {
   public:
    struct Options {
        bool allow_unsafe = false;
        bool dry_run = false;
        bool emit_diff = false;
        std::size_t diff_context = 3;
    };

    /// @brief Validates that no two edits conflict and all are in bounds.
    [[nodiscard]] static bool validate(
        std::string_view source, std::span<const FixIt> edits,
        std::string* error = nullptr);

    /// @brief Applies non-overlapping edits and normalizes replacement newlines.
    [[nodiscard]] static FixApplyResult apply(
        std::string_view source, std::span<const FixIt> edits,
        bool allow_unsafe = false);

    /// @brief Applies a set of findings to in-memory source.
    [[nodiscard]] static FixApplyResult apply_findings(
        std::string_view source, std::span<const Finding> findings,
        FixMode mode);

    /// @brief Emits a unified diff between `before` and `after`.
    [[nodiscard]] static std::string unifiedDiff(std::string_view path,
                                                 std::string_view before,
                                                 std::string_view after,
                                                 std::size_t context = 3);

    /// @brief Reads and updates a file, preserving permissions and line endings.
    ///
    /// When `options.dry_run` is true the file is left untouched. When
    /// `options.emit_diff` is true the unified diff is written to `diff_out`.
    [[nodiscard]] static FixApplyResult apply_file(
        const std::filesystem::path& path, std::span<const FixIt> edits,
        const Options& options = {}, std::ostream* diff_out = nullptr);

    /// @brief Returns the dominant line-ending style of `source`.
    [[nodiscard]] static std::string_view lineEnding(std::string_view source) noexcept;

    /// @brief Rewrites replacement newlines to the source's line-ending style.
    [[nodiscard]] static std::string normalizeLineEndings(
        std::string_view replacement, std::string_view source);
};

}  // namespace cora::vet

#endif  // CORA_TOOLS_VET_FIX_IT_ENGINE_H
