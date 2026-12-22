/**
 * @file FormatResult.h
 * @brief Result and diagnostic value types returned by the formatter API.
 */
#ifndef CORA_TOOLS_FMT_FORMATRESULT_H
#define CORA_TOOLS_FMT_FORMATRESULT_H

#include <Cora/Core/Diagnostic.h>

#include <cstdint>
#include <string>
#include <vector>

namespace cora::fmt {

/// @brief A formatter warning or syntax error with byte-range location.
struct FormatDiagnostic {
    diag::Severity severity = diag::Severity::Error;
    std::uint32_t startOffset = 0;
    std::uint32_t endOffset = 0;
    std::string message;
};

/// @brief Outcome of formatting one source buffer.
struct FormatResult {
    /// Formatted text. On failure this equals the original input (or empty
    /// when the result reports a fatal failure).
    std::string output;
    /// True when `output` differs from the original source bytes.
    bool changed = false;
    /// False when the input failed lexing/parsing/validation. The caller must
    /// not write `output` in that case.
    bool success = true;
    /// Diagnostics produced while validating or formatting the input.
    std::vector<FormatDiagnostic> diagnostics;
};

}  // namespace cora::fmt

#endif  // CORA_TOOLS_FMT_FORMATRESULT_H
