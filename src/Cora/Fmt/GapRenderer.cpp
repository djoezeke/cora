/**
 * @file GapRenderer.cpp
 * @brief Source line mapping, token/comment collection, and directive parsing.
 */
#include "Internal.h"

#include <Cora/Lexer/Lexer.h>

#include <algorithm>
#include <cctype>

namespace cora::fmt::detail {
namespace {

[[nodiscard]] std::string_view trimAscii(std::string_view text) noexcept {
    while (!text.empty()) {
        const unsigned char c = static_cast<unsigned char>(text.front());
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' ||
            c == '\v') {
            text.remove_prefix(1);
        } else {
            break;
        }
    }
    while (!text.empty()) {
        const unsigned char c = static_cast<unsigned char>(text.back());
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' ||
            c == '\v') {
            text.remove_suffix(1);
        } else {
            break;
        }
    }
    return text;
}

[[nodiscard]] bool onlyHorizontalWhitespace(std::string_view text) noexcept {
    for (const char ch : text) {
        if (ch != ' ' && ch != '\t' && ch != '\f' && ch != '\v') {
            return false;
        }
    }
    return true;
}

[[nodiscard]] std::optional<std::string> normalizedCommentBody(
    std::string_view text, CommentKind kind) {
    if (kind == CommentKind::Line || kind == CommentKind::DocLine) {
        std::size_t prefix = 2;
        if (text.size() >= 3 && text[2] == '!') {
            prefix = 3;
        }
        if (text.size() >= prefix) {
            text.remove_prefix(prefix);
        }
        return std::string(trimAscii(text));
    }
    if (text.size() >= 2 && text[0] == '/' && text[1] == '*') {
        text.remove_prefix(2);
        if (!text.empty() && text.front() == '!') {
            text.remove_prefix(1);
        }
    }
    if (text.size() >= 2 && text.ends_with("*/")) {
        text.remove_suffix(2);
    }
    std::string combined;
    std::size_t pos = 0;
    while (pos <= text.size()) {
        const std::size_t nl = text.find('\n', pos);
        std::string_view line =
            text.substr(pos, nl == std::string_view::npos ? text.size() - pos
                                                          : nl - pos);
        while (!line.empty() && (line.front() == ' ' || line.front() == '\t' ||
                                 line.front() == '\r')) {
            line.remove_prefix(1);
        }
        if (!line.empty() && line.front() == '*') {
            line.remove_prefix(1);
            while (!line.empty() &&
                   (line.front() == ' ' || line.front() == '\t')) {
                line.remove_prefix(1);
            }
        }
        line = trimAscii(line);
        if (!line.empty()) {
            if (!combined.empty()) {
                combined.push_back(' ');
            }
            combined.append(line.data(), line.size());
        }
        if (nl == std::string_view::npos) {
            break;
        }
        pos = nl + 1;
    }
    return combined;
}

void appendComment(std::vector<Element>& out, std::string_view source,
                   ByteOffset start, ByteOffset end, CommentKind kind) {
    Element element;
    element.kind = Element::Kind::Comment;
    element.commentKind = kind;
    element.start = start;
    element.end = end;
    element.text = source.substr(start, end - start);
    element.directive = parseDirective(element.text, kind);
    out.push_back(element);
}

void scanGap(std::string_view source, std::size_t from, std::size_t to,
             std::vector<Element>& out) {
    std::size_t pos = from;
    while (pos < to) {
        const char ch = source[pos];
        if (ch == '/' && pos + 1 < to && source[pos + 1] == '/') {
            const std::size_t start = pos;
            pos += 2;
            while (pos < to && source[pos] != '\n' && source[pos] != '\r') {
                ++pos;
            }
            appendComment(out, source, static_cast<ByteOffset>(start),
                          static_cast<ByteOffset>(pos), CommentKind::Line);
            continue;
        }
        if (ch == '/' && pos + 1 < to && source[pos + 1] == '*') {
            const std::size_t start = pos;
            pos += 2;
            int depth = 1;
            while (pos < to && depth > 0) {
                if (pos + 1 < to && source[pos] == '/' &&
                    source[pos + 1] == '*') {
                    ++depth;
                    pos += 2;
                } else if (pos + 1 < to && source[pos] == '*' &&
                           source[pos + 1] == '/') {
                    --depth;
                    pos += 2;
                } else {
                    ++pos;
                }
            }
            appendComment(out, source, static_cast<ByteOffset>(start),
                          static_cast<ByteOffset>(pos), CommentKind::Block);
            continue;
        }
        ++pos;
    }
}

[[nodiscard]] CommentKind classifyDocComment(std::string_view text) noexcept {
    if (text.size() >= 3 && text[0] == '/' && text[1] == '/' &&
        text[2] == '!') {
        return CommentKind::DocLine;
    }
    return CommentKind::DocBlock;
}

}  // namespace

LineMap::LineMap(std::string_view source) : source_(source) {
    starts_.push_back(0);
    for (std::size_t i = 0; i < source.size(); ++i) {
        if (source[i] == '\r') {
            if (i + 1 < source.size() && source[i + 1] == '\n') {
                ++i;
            }
            starts_.push_back(static_cast<std::uint32_t>(i + 1));
        } else if (source[i] == '\n') {
            starts_.push_back(static_cast<std::uint32_t>(i + 1));
        }
    }
}

std::uint32_t LineMap::lineOf(std::size_t offset) const noexcept {
    if (starts_.empty()) {
        return 0;
    }
    if (offset >= source_.size()) {
        return static_cast<std::uint32_t>(starts_.size() - 1);
    }
    const auto it = std::upper_bound(
        starts_.begin(), starts_.end(), static_cast<std::uint32_t>(offset));
    if (it == starts_.begin()) {
        return 0;
    }
    return static_cast<std::uint32_t>((it - starts_.begin()) - 1);
}

std::size_t LineMap::lineStart(std::uint32_t line) const noexcept {
    if (line >= starts_.size()) {
        return source_.size();
    }
    return starts_[line];
}

std::size_t LineMap::lineContentEnd(std::uint32_t line) const noexcept {
    std::size_t end = lineEnd(line);
    if (end > lineStart(line) && end <= source_.size() &&
        source_[end - 1] == '\n') {
        --end;
        if (end > lineStart(line) && source_[end - 1] == '\r') {
            --end;
        }
    } else if (end > lineStart(line) && source_[end - 1] == '\r') {
        --end;
    }
    return end;
}

std::size_t LineMap::lineEnd(std::uint32_t line) const noexcept {
    if (line + 1 < starts_.size()) {
        return starts_[line + 1];
    }
    return source_.size();
}

std::vector<Element> collectElements(std::string_view source,
                                     const LineMap& lines) {
    std::vector<Element> elements;
    elements.reserve(source.size() / 4 + 16);

    lexer::Lexer lexer(source, lexer::Config{true});
    std::size_t previousEnd = 0;
    for (;;) {
        const Token token = lexer.next();
        if (token.tag == TokenTag::T_EOF) {
            break;
        }
        if (token.loc.start > previousEnd) {
            scanGap(source, previousEnd, token.loc.start, elements);
        }
        Element element;
        element.kind = Element::Kind::Token;
        element.tag = token.tag;
        element.start = token.loc.start;
        element.end = token.loc.end;
        element.text = source.substr(element.start, element.end - element.start);
        if (token.tag == TokenTag::T_DOC_COMMENT) {
            element.kind = Element::Kind::Comment;
            element.commentKind = classifyDocComment(element.text);
            element.directive =
                parseDirective(element.text, element.commentKind);
        }
        elements.push_back(element);
        previousEnd = token.loc.end;
    }
    if (previousEnd < source.size()) {
        scanGap(source, previousEnd, source.size(), elements);
    }

    for (std::size_t i = 0; i < elements.size(); ++i) {
        Element& element = elements[i];
        element.startLine = lines.lineOf(element.start);
        const std::size_t endProbe =
            element.end > element.start ? element.end - 1 : element.start;
        element.endLine = lines.lineOf(endProbe);
        const std::size_t lineStart = lines.lineStart(element.startLine);
        element.lineStartOnly = onlyHorizontalWhitespace(
            source.substr(lineStart, element.start - lineStart));
        element.isTrailingComment =
            element.kind == Element::Kind::Comment && !element.lineStartOnly;
        if (i > 0) {
            const std::uint32_t previousLine = elements[i - 1].endLine;
            if (element.startLine > previousLine + 1) {
                element.blankLinesBefore = static_cast<int>(
                    element.startLine - previousLine - 1);
                if (element.blankLinesBefore > 1) {
                    element.blankLinesBefore = 1;
                }
            }
        }
    }
    return elements;
}

DirectiveKind parseDirective(std::string_view commentText,
                             CommentKind kind) noexcept {
    const std::optional<std::string> body =
        normalizedCommentBody(commentText, kind);
    if (!body || body->empty()) {
        return DirectiveKind::None;
    }
    constexpr std::string_view prefix = "cora-fmt:";
    if (body->size() < prefix.size() ||
        body->compare(0, prefix.size(), prefix) != 0) {
        return DirectiveKind::None;
    }
    std::string_view rest(*body);
    rest.remove_prefix(prefix.size());
    rest = trimAscii(rest);
    if (rest == "off") {
        return DirectiveKind::Off;
    }
    if (rest == "on") {
        return DirectiveKind::On;
    }
    if (rest == "skip") {
        return DirectiveKind::Skip;
    }
    if (rest == "ignore-file") {
        return DirectiveKind::IgnoreFile;
    }
    return DirectiveKind::None;
}

bool isKeyword(TokenTag tag) noexcept {
    const auto value = static_cast<std::uint8_t>(tag);
    const auto first = static_cast<std::uint8_t>(TokenTag::KEYWORD_START);
    const auto last = static_cast<std::uint8_t>(TokenTag::KEYWORD_END);
    return value > first && value < last;
}

}  // namespace cora::fmt::detail
