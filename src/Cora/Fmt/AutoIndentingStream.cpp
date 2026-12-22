/**
 * @file AutoIndentingStream.cpp
 * @brief Implements display-width measurement and lazy-indenting output.
 */
#include <Cora/Tools/Fmt/AutoIndentingStream.h>

#include <cstdint>
#include <string_view>

namespace cora::fmt {
namespace {

struct Utf8Scalar {
    std::uint32_t codePoint = 0;
    std::size_t length = 1;
};

[[nodiscard]] Utf8Scalar decodeUtf8(std::string_view text,
                                    std::size_t index) noexcept {
    const unsigned char first = static_cast<unsigned char>(text[index]);
    if (first < 0x80) {
        return {first, 1};
    }
    std::size_t length = 0;
    std::uint32_t cp = 0;
    if ((first & 0xE0) == 0xC0) {
        length = 2;
        cp = first & 0x1F;
    } else if ((first & 0xF0) == 0xE0) {
        length = 3;
        cp = first & 0x0F;
    } else if ((first & 0xF8) == 0xF0) {
        length = 4;
        cp = first & 0x07;
    } else {
        return {first, 1};
    }
    if (index + length > text.size()) {
        return {first, 1};
    }
    for (std::size_t k = 1; k < length; ++k) {
        const unsigned char next =
            static_cast<unsigned char>(text[index + k]);
        if ((next & 0xC0) != 0x80) {
            return {first, 1};
        }
        cp = (cp << 6) | (next & 0x3F);
    }
    if ((length == 2 && cp < 0x80) || (length == 3 && cp < 0x800) ||
        (length == 4 && cp < 0x10000) || cp > 0x10FFFF ||
        (cp >= 0xD800 && cp <= 0xDFFF)) {
        return {first, 1};
    }
    return {cp, length};
}

[[nodiscard]] bool isCombining(std::uint32_t cp) noexcept {
    return (cp >= 0x0300 && cp <= 0x036F) ||
           (cp >= 0x1AB0 && cp <= 0x1AFF) ||
           (cp >= 0x1DC0 && cp <= 0x1DFF) ||
           (cp >= 0x20D0 && cp <= 0x20FF) ||
           (cp >= 0xFE20 && cp <= 0xFE2F) ||
           (cp >= 0xFE00 && cp <= 0xFE0F) ||
           (cp >= 0x200B && cp <= 0x200F) ||
           cp == 0xFEFF;
}

[[nodiscard]] bool isWide(std::uint32_t cp) noexcept {
    return (cp >= 0x1100 && cp <= 0x115F) ||
           (cp >= 0x2329 && cp <= 0x232A) ||
           (cp >= 0x2E80 && cp <= 0x303E) ||
           (cp >= 0x3041 && cp <= 0x33FF) ||
           (cp >= 0x3400 && cp <= 0x4DBF) ||
           (cp >= 0x4E00 && cp <= 0x9FFF) ||
           (cp >= 0xA000 && cp <= 0xA4CF) ||
           (cp >= 0xAC00 && cp <= 0xD7A3) ||
           (cp >= 0xF900 && cp <= 0xFAFF) ||
           (cp >= 0xFE10 && cp <= 0xFE19) ||
           (cp >= 0xFE30 && cp <= 0xFE6F) ||
           (cp >= 0xFF00 && cp <= 0xFF60) ||
           (cp >= 0xFFE0 && cp <= 0xFFE6) ||
           (cp >= 0x1F300 && cp <= 0x1FAFF) ||
           (cp >= 0x20000 && cp <= 0x3FFFD);
}

[[nodiscard]] std::size_t scalarWidth(std::uint32_t cp,
                                      unsigned tabWidth) noexcept {
    if (cp == '\t') {
        return tabWidth;
    }
    if (cp < 0x20 || (cp >= 0x7F && cp < 0xA0)) {
        return 0;
    }
    if (isCombining(cp)) {
        return 0;
    }
    return isWide(cp) ? 2 : 1;
}

}  // namespace

std::size_t displayWidth(std::string_view text, unsigned tabWidth) noexcept {
    std::size_t column = 0;
    std::size_t index = 0;
    const unsigned tab = tabWidth == 0 ? 4 : tabWidth;
    while (index < text.size()) {
        const unsigned char byte = static_cast<unsigned char>(text[index]);
        if (byte == '\t') {
            column += tab - (column % tab);
            ++index;
            continue;
        }
        if (byte == '\n' || byte == '\r') {
            column = 0;
            ++index;
            continue;
        }
        Utf8Scalar scalar = decodeUtf8(text, index);
        column += scalarWidth(scalar.codePoint, tab);
        index += scalar.length;
    }
    return column;
}

AutoIndentingStream::AutoIndentingStream(const FormatOptions& options,
                                         bool useCRLF)
    : options_(options), useCRLF_(useCRLF) {}

void AutoIndentingStream::trimLineTrailingSpaces() {
    while (output_.size() > lineStartPos_ &&
           (output_.back() == ' ' || output_.back() == '\t')) {
        output_.pop_back();
    }
}

void AutoIndentingStream::emitIndent() {
    if (!pendingIndent_) {
        return;
    }
    pendingIndent_ = false;
    if (options_.indentStyle == FormatOptions::IndentStyle::Tab) {
        output_.append(indent_, '\t');
        column_ = indent_ * options_.indentWidth;
        return;
    }
    const std::size_t count =
        static_cast<std::size_t>(indent_) * options_.indentWidth;
    output_.append(count, ' ');
    column_ = static_cast<unsigned>(count);
}

void AutoIndentingStream::write(std::string_view text) {
    if (text.empty()) {
        return;
    }
    if (pendingIndent_) {
        emitIndent();
    }
    output_.append(text.data(), text.size());
    column_ += static_cast<unsigned>(
        displayWidth(text, options_.indentWidth));
    lineStart_ = false;
}

void AutoIndentingStream::writeRaw(std::string_view text) {
    if (text.empty()) {
        return;
    }
    pendingIndent_ = false;
    output_.append(text.data(), text.size());
    std::size_t cursor = 0;
    while (cursor < text.size()) {
        const char ch = text[cursor];
        if (ch == '\r') {
            ++cursor;
            if (cursor < text.size() && text[cursor] == '\n') {
                ++cursor;
            }
            lineStartPos_ = output_.size() - (text.size() - cursor);
            lineStart_ = true;
            pendingIndent_ = true;
            column_ = 0;
            continue;
        }
        if (ch == '\n') {
            ++cursor;
            lineStartPos_ = output_.size() - (text.size() - cursor);
            lineStart_ = true;
            pendingIndent_ = true;
            column_ = 0;
            continue;
        }
        const std::size_t segmentStart = cursor;
        while (cursor < text.size() && text[cursor] != '\r' &&
               text[cursor] != '\n') {
            ++cursor;
        }
        column_ += static_cast<unsigned>(displayWidth(
            text.substr(segmentStart, cursor - segmentStart),
            options_.indentWidth));
        lineStart_ = false;
    }
}

void AutoIndentingStream::space() {
    if (output_.empty() || lineStart_) {
        return;
    }
    if (output_.back() == ' ' || output_.back() == '\t' ||
        output_.back() == '\n') {
        return;
    }
    if (pendingIndent_) {
        return;
    }
    if (output_.back() == '\r') {
        return;
    }
    output_.push_back(' ');
    ++column_;
}

void AutoIndentingStream::newline() {
    if (lineStart_ && pendingIndent_) {
        // Already at the start of a fresh line.
        return;
    }
    if (pendingIndent_) {
        lineStart_ = true;
        return;
    }
    trimLineTrailingSpaces();
    output_.append(useCRLF_ ? "\r\n" : "\n");
    lineStartPos_ = output_.size();
    column_ = 0;
    lineStart_ = true;
    pendingIndent_ = true;
}

void AutoIndentingStream::blankLine() {
    if (output_.empty()) {
        return;
    }
    if (!lineStart_) {
        newline();
    }
    // Inspect the line before the most recent terminator. If it was already
    // empty, a blank line is present and nothing needs to be appended.
    std::size_t end = output_.size();
    if (end >= 2 && output_[end - 2] == '\r' && output_[end - 1] == '\n') {
        end -= 2;
    } else if (end >= 1 && output_[end - 1] == '\n') {
        end -= 1;
    } else {
        return;
    }
    bool alreadyBlank = false;
    if (end >= 2 && output_[end - 2] == '\r' && output_[end - 1] == '\n') {
        alreadyBlank = true;
    } else if (end >= 1 && output_[end - 1] == '\n') {
        alreadyBlank = true;
    }
    if (alreadyBlank) {
        lineStart_ = true;
        pendingIndent_ = true;
        column_ = 0;
        return;
    }
    output_.append(useCRLF_ ? "\r\n" : "\n");
    lineStartPos_ = output_.size();
    column_ = 0;
    lineStart_ = true;
    pendingIndent_ = true;
}

void AutoIndentingStream::indent() {
    ++indent_;
    if (lineStart_ && !pendingIndent_) {
        pendingIndent_ = true;
    }
}

void AutoIndentingStream::dedent() {
    if (indent_ > 0) {
        --indent_;
    }
    if (lineStart_) {
        pendingIndent_ = true;
    }
}

void AutoIndentingStream::setIndentLevel(unsigned level) {
    indent_ = level;
    if (lineStart_) {
        pendingIndent_ = true;
    }
}

}  // namespace cora::fmt
