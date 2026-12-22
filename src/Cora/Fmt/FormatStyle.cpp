/**
 * @file FormatStyle.cpp
 * @brief Implements option parsing and validation helpers.
 */
#include <Cora/Tools/Fmt/FormatStyle.h>

namespace cora::fmt {
namespace {
[[nodiscard]] bool equalsIgnoreCase(std::string_view lhs,
                                    std::string_view rhs) noexcept {
    if (lhs.size() != rhs.size()) {
        return false;
    }
    for (std::size_t i = 0; i < lhs.size(); ++i) {
        char a = lhs[i];
        char b = rhs[i];
        if (a >= 'A' && a <= 'Z') {
            a = static_cast<char>(a - 'A' + 'a');
        }
        if (b >= 'A' && b <= 'Z') {
            b = static_cast<char>(b - 'A' + 'a');
        }
        if (a != b) {
            return false;
        }
    }
    return true;
}
}  // namespace

bool parseIndentStyle(std::string_view text,
                      FormatOptions::IndentStyle& out) {
    if (equalsIgnoreCase(text, "space") || equalsIgnoreCase(text, "spaces")) {
        out = FormatOptions::IndentStyle::Space;
        return true;
    }
    if (equalsIgnoreCase(text, "tab") || equalsIgnoreCase(text, "tabs")) {
        out = FormatOptions::IndentStyle::Tab;
        return true;
    }
    return false;
}

bool parseLineEnding(std::string_view text, FormatOptions::LineEnding& out) {
    if (equalsIgnoreCase(text, "auto")) {
        out = FormatOptions::LineEnding::Auto;
        return true;
    }
    if (equalsIgnoreCase(text, "lf") || equalsIgnoreCase(text, "unix")) {
        out = FormatOptions::LineEnding::LF;
        return true;
    }
    if (equalsIgnoreCase(text, "crlf") || equalsIgnoreCase(text, "windows")) {
        out = FormatOptions::LineEnding::CRLF;
        return true;
    }
    return false;
}

bool parseTrailingComma(std::string_view text,
                        FormatOptions::TrailingComma& out) {
    if (equalsIgnoreCase(text, "preserve")) {
        out = FormatOptions::TrailingComma::Preserve;
        return true;
    }
    if (equalsIgnoreCase(text, "always")) {
        out = FormatOptions::TrailingComma::Always;
        return true;
    }
    if (equalsIgnoreCase(text, "never")) {
        out = FormatOptions::TrailingComma::Never;
        return true;
    }
    return false;
}

bool parseBraceStyle(std::string_view text,
                     FormatOptions::BraceStyle& out) {
    if (equalsIgnoreCase(text, "same-line") ||
        equalsIgnoreCase(text, "same_line") ||
        equalsIgnoreCase(text, "sameline")) {
        out = FormatOptions::BraceStyle::SameLine;
        return true;
    }
    if (equalsIgnoreCase(text, "next-line") ||
        equalsIgnoreCase(text, "next_line") ||
        equalsIgnoreCase(text, "nextline")) {
        out = FormatOptions::BraceStyle::NextLine;
        return true;
    }
    return false;
}

std::string_view toString(FormatOptions::IndentStyle value) {
    return value == FormatOptions::IndentStyle::Tab ? "tab" : "space";
}

std::string_view toString(FormatOptions::LineEnding value) {
    switch (value) {
        case FormatOptions::LineEnding::Auto:
            return "auto";
        case FormatOptions::LineEnding::LF:
            return "lf";
        case FormatOptions::LineEnding::CRLF:
            return "crlf";
    }
    return "auto";
}

std::string_view toString(FormatOptions::TrailingComma value) {
    switch (value) {
        case FormatOptions::TrailingComma::Preserve:
            return "preserve";
        case FormatOptions::TrailingComma::Always:
            return "always";
        case FormatOptions::TrailingComma::Never:
            return "never";
    }
    return "preserve";
}

std::string_view toString(FormatOptions::BraceStyle value) {
    return value == FormatOptions::BraceStyle::NextLine ? "next-line"
                                                        : "same-line";
}

bool validateOptions(const FormatOptions& options, std::string& error) {
    if (options.indentWidth == 0 || options.indentWidth > 16) {
        error = "indent width must be between 1 and 16";
        return false;
    }
    if (options.lineWidth < 20 || options.lineWidth > 10000) {
        error = "line width must be between 20 and 10000";
        return false;
    }
    switch (options.indentStyle) {
        case FormatOptions::IndentStyle::Space:
        case FormatOptions::IndentStyle::Tab:
            break;
        default:
            error = "invalid indent style";
            return false;
    }
    switch (options.lineEnding) {
        case FormatOptions::LineEnding::Auto:
        case FormatOptions::LineEnding::LF:
        case FormatOptions::LineEnding::CRLF:
            break;
        default:
            error = "invalid line ending";
            return false;
    }
    switch (options.trailingComma) {
        case FormatOptions::TrailingComma::Preserve:
        case FormatOptions::TrailingComma::Always:
        case FormatOptions::TrailingComma::Never:
            break;
        default:
            error = "invalid trailing comma policy";
            return false;
    }
    switch (options.braceStyle) {
        case FormatOptions::BraceStyle::SameLine:
        case FormatOptions::BraceStyle::NextLine:
            break;
        default:
            error = "invalid brace style";
            return false;
    }
    return true;
}

}  // namespace cora::fmt
