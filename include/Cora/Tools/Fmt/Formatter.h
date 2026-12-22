/**
 * @file Formatter.h
 * @brief Public entry points for formatting Cora source text.
 */
#ifndef CORA_TOOLS_FMT_FORMATTER_H
#define CORA_TOOLS_FMT_FORMATTER_H

#include <Cora/Core/DiagnosticEngine.h>
#include <Cora/Core/SourceLocation.h>
#include <Cora/Tools/Fmt/FormatOptions.h>
#include <Cora/Tools/Fmt/FormatResult.h>

#include <string_view>

namespace cora::fmt {

/// @brief Convenience alias used by the formatter API.
using SourceView = std::string_view;

/**
 * @brief Formats one Cora source buffer.
 *
 * The source is lexed and parsed before any bytes are emitted. If the input
 * contains syntax errors, `FormatResult::success` is false, `output` is the
 * original source, and the diagnostics describe the syntax failures.
 *
 * @param[in] source UTF-8 source bytes.
 * @param[in] options Formatting configuration.
 * @return Formatting result; deterministic and idempotent on success.
 */
[[nodiscard]] FormatResult format(SourceView source,
                                  const FormatOptions& options = {});

/**
 * @brief Formats one source buffer and reports diagnostics through the
 *        compiler's DiagnosticEngine.
 *
 * Parse errors and suppression warnings are both appended to `diagnostics`.
 * `file_id` is attached to emitted spans so emitters can resolve the source
 * through a SourceManager.
 */
[[nodiscard]] FormatResult format(SourceView source,
                                  const FormatOptions& options,
                                  diag::DiagnosticEngine& diagnostics,
                                  core::FileID file_id = core::INVALID_FILE_ID);

}  // namespace cora::fmt

#endif  // CORA_TOOLS_FMT_FORMATTER_H
