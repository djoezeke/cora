/**
 * @file FormatOptions.h
 * @brief Public configuration types for the Cora source formatter.
 */
#ifndef CORA_TOOLS_FMT_FORMATOPTIONS_H
#define CORA_TOOLS_FMT_FORMATOPTIONS_H

#include <cstdint>

namespace cora::fmt {

/**
 * @brief Formatting policy applied to one source buffer.
 *
 * The defaults match the documented `cora fmt` defaults: four spaces per
 * indentation level, a maximum line width of 100 display columns, automatic
 * line-ending selection, preserved trailing commas, and same-line braces.
 */
struct FormatOptions {
    /** @brief How indentation levels are rendered. */
    enum class IndentStyle : std::uint8_t {
        Space,  ///< Emit spaces.
        Tab,    ///< Emit one tab per indentation level.
    };

    /** @brief Line-ending selection. */
    enum class LineEnding : std::uint8_t {
        Auto,  ///< Keep CRLF when the input consistently uses it, else LF.
        LF,    ///< Emit `\n`.
        CRLF,  ///< Emit `\r\n`.
    };

    /** @brief Trailing-comma policy for comma-separated lists. */
    enum class TrailingComma : std::uint8_t {
        Preserve,  ///< Keep the original presence or absence of a trailing comma.
        Always,    ///< Add a trailing comma to multiline comma-separated lists.
        Never,     ///< Remove trailing commas where the grammar permits.
    };

    /** @brief Opening-brace placement for block constructs. */
    enum class BraceStyle : std::uint8_t {
        SameLine,  ///< `header {`
        NextLine,  ///< `header` followed by `{` on the next line.
    };

    IndentStyle indentStyle = IndentStyle::Space;
    LineEnding lineEnding = LineEnding::Auto;
    TrailingComma trailingComma = TrailingComma::Preserve;
    BraceStyle braceStyle = BraceStyle::SameLine;

    unsigned indentWidth = 4;
    unsigned lineWidth = 100;
};

}  // namespace cora::fmt

#endif  // CORA_TOOLS_FMT_FORMATOPTIONS_H
