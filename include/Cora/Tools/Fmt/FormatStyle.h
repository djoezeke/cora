/**
 * @file FormatStyle.h
 * @brief Style parsing/validation helpers shared by the API and CLI.
 */
#ifndef CORA_TOOLS_FMT_FORMATSTYLE_H
#define CORA_TOOLS_FMT_FORMATSTYLE_H

#include <Cora/Tools/Fmt/FormatOptions.h>

#include <string>
#include <string_view>

namespace cora::fmt {

/// @brief Validates a `--indent-style` spelling (`space` or `tab`).
[[nodiscard]] bool parseIndentStyle(std::string_view text,
                                    FormatOptions::IndentStyle& out);
/// @brief Validates a `--line-ending` spelling (`auto`, `lf`, or `crlf`).
[[nodiscard]] bool parseLineEnding(std::string_view text,
                                   FormatOptions::LineEnding& out);
/// @brief Validates a `--trailing-comma` spelling.
[[nodiscard]] bool parseTrailingComma(std::string_view text,
                                      FormatOptions::TrailingComma& out);
/// @brief Validates a `--brace-style` spelling (`same-line` or `next-line`).
[[nodiscard]] bool parseBraceStyle(std::string_view text,
                                   FormatOptions::BraceStyle& out);

/** @brief Returns the CLI spelling of an indent style. */
[[nodiscard]] std::string_view toString(FormatOptions::IndentStyle value);
/** @brief Returns the CLI spelling of a line ending. */
[[nodiscard]] std::string_view toString(FormatOptions::LineEnding value);
/** @brief Returns the CLI spelling of a trailing-comma policy. */
[[nodiscard]] std::string_view toString(FormatOptions::TrailingComma value);
/** @brief Returns the CLI spelling of a brace style. */
[[nodiscard]] std::string_view toString(FormatOptions::BraceStyle value);

/**
 * @brief Validates a complete option set.
 *
 * @param[in] options Options to validate.
 * @param[out] error Human-readable reason on failure.
 * @return True when widths and enums are valid.
 */
[[nodiscard]] bool validateOptions(const FormatOptions& options,
                                   std::string& error);

}  // namespace cora::fmt

#endif  // CORA_TOOLS_FMT_FORMATSTYLE_H
