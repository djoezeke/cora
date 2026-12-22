/**
 * @file Formatter.cpp
 * @brief Implements source-aware Cora formatting over lexer tokens, parsed
 *        AST ranges, comments, suppressions, and layout rules.
 */
#include <Cora/Tools/Fmt/Formatter.h>
#include <Cora/Tools/Fmt/AutoIndentingStream.h>
#include <Cora/Tools/Fmt/FormatStyle.h>

#include "Internal.h"

#include <Cora/Core/Diagnostic.h>
#include <Cora/Core/SourceLocation.h>
#include <Cora/Lexer/Token.h>
#include <Cora/Parser/Parser.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace cora::fmt {
namespace {

using detail::ByteOffset;
using detail::ByteRange;
using detail::CommentKind;
using detail::DirectiveKind;
using detail::Element;
using detail::LineMap;
using detail::SuppressionResult;
using TokenTag = cora::Token::Tag;

constexpr std::string_view kCode = "cora-fmt";

[[nodiscard]] bool isLiteralTag(TokenTag tag) noexcept {
    return tag == TokenTag::T_INTLIT || tag == TokenTag::T_FLTLIT ||
           tag == TokenTag::T_STRLIT || tag == TokenTag::T_CHARLIT;
}

[[nodiscard]] bool isWordTag(TokenTag tag) noexcept {
    return tag == TokenTag::T_IDENT || tag == TokenTag::T_SELF ||
           isLiteralTag(tag) || detail::isKeyword(tag);
}

[[nodiscard]] bool isControlKeyword(TokenTag tag) noexcept {
    return tag == TokenTag::T_IF || tag == TokenTag::T_WHILE ||
           tag == TokenTag::T_FOR || tag == TokenTag::T_SWITCH ||
           tag == TokenTag::T_MATCH;
}

[[nodiscard]] bool isBlockHeaderKeyword(TokenTag tag) noexcept {
    switch (tag) {
        case TokenTag::T_FUNC:
        case TokenTag::T_IF:
        case TokenTag::T_ELSE:
        case TokenTag::T_WHILE:
        case TokenTag::T_FOR:
        case TokenTag::T_SWITCH:
        case TokenTag::T_MATCH:
        case TokenTag::T_UNSAFE:
        case TokenTag::T_STRUCT:
        case TokenTag::T_UNION:
        case TokenTag::T_ENUM:
        case TokenTag::T_TEST:
        case TokenTag::T_MACRO:
        case TokenTag::T_ASYNC:
        case TokenTag::T_TRY:
        case TokenTag::T_CATCH:
        case TokenTag::T_DEFER:
        case TokenTag::T_DO:
            return true;
        default:
            return false;
    }
}

[[nodiscard]] bool isAggregateKeyword(TokenTag tag) noexcept {
    return tag == TokenTag::T_STRUCT || tag == TokenTag::T_UNION ||
           tag == TokenTag::T_ENUM;
}

[[nodiscard]] bool isBinaryOperatorTag(TokenTag tag) noexcept {
    switch (tag) {
        case TokenTag::T_ASSIGN:
        case TokenTag::T_COLONEQ:
        case TokenTag::T_PLUSEQ:
        case TokenTag::T_MINUSEQ:
        case TokenTag::T_MULEQ:
        case TokenTag::T_DIVEQ:
        case TokenTag::T_MODEQ:
        case TokenTag::T_ANDEQ:
        case TokenTag::T_OREQ:
        case TokenTag::T_XOREQ:
        case TokenTag::T_SHLEQ:
        case TokenTag::T_SHREQ:
        case TokenTag::T_PLUS:
        case TokenTag::T_MINUS:
        case TokenTag::T_MUL:
        case TokenTag::T_DIV:
        case TokenTag::T_MOD:
        case TokenTag::T_EQ:
        case TokenTag::T_NEQ:
        case TokenTag::T_LT:
        case TokenTag::T_GT:
        case TokenTag::T_LTEQ:
        case TokenTag::T_GTEQ:
        case TokenTag::T_SHL:
        case TokenTag::T_SHR:
        case TokenTag::T_BITAND:
        case TokenTag::T_BITOR:
        case TokenTag::T_XOR:
        case TokenTag::T_ANDAND:
        case TokenTag::T_OROR:
        case TokenTag::T_ARROW:
        case TokenTag::T_FATARROW:
        case TokenTag::T_DOTASSIGN:
        case TokenTag::T_DOTEQ:
        case TokenTag::T_DOTNEQ:
            return true;
        default:
            return false;
    }
}

[[nodiscard]] bool canEndExpression(TokenTag tag) noexcept {
    if (tag == TokenTag::T_IDENT || tag == TokenTag::T_SELF ||
        isLiteralTag(tag)) {
        return true;
    }
    switch (tag) {
        case TokenTag::T_RPAREN:
        case TokenTag::T_RBRACKET:
        case TokenTag::T_RCURLY:
        case TokenTag::T_INC:
        case TokenTag::T_DEC:
        case TokenTag::T_QUESTION:
            return true;
        default:
            return false;
    }
}

[[nodiscard]] bool isOpenDelimiter(TokenTag tag) noexcept {
    return tag == TokenTag::T_LPAREN || tag == TokenTag::T_LBRACKET ||
           tag == TokenTag::T_LCURLY;
}

[[nodiscard]] bool isCloseDelimiter(TokenTag tag) noexcept {
    return tag == TokenTag::T_RPAREN || tag == TokenTag::T_RBRACKET ||
           tag == TokenTag::T_RCURLY;
}

[[nodiscard]] TokenTag matchingClose(TokenTag tag) noexcept {
    switch (tag) {
        case TokenTag::T_LPAREN:
            return TokenTag::T_RPAREN;
        case TokenTag::T_LBRACKET:
            return TokenTag::T_RBRACKET;
        case TokenTag::T_LCURLY:
            return TokenTag::T_RCURLY;
        default:
            return TokenTag::T_EOF;
    }
}

struct GroupInfo {
    enum class OpenKind : std::uint8_t {
        Paren,
        GroupingParen,
        ControlParen,
        FunctionTypeParen,
        TupleParen,
        Bracket,
        ArrayBracket,
        Block,
        AggregateBlock,
        SwitchBlock,
        BraceInit,
        ImportList,
    };

    bool isOpen = false;
    TokenTag tag = TokenTag::T_EOF;
    std::size_t match = std::numeric_limits<std::size_t>::max();
    OpenKind kind = OpenKind::Paren;
    bool empty = true;
    bool hasTopLevelComma = false;
    bool hasLineBreakingComment = false;
    bool originalMultiline = false;
    bool hasTopLevelSemicolon = false;
    bool hasTopLevelArrow = false;
    std::size_t commaCount = 0;
    std::size_t flatWidth = 0;
    bool eligibleTrailing = false;
};

struct OperatorInfo {
    bool binary = false;
    bool unaryPrefix = false;
    bool attachedPostfix = false;
    bool genericOpen = false;
    bool genericClose = false;
    bool closureOpen = false;
    bool closureClose = false;
};

void appendDiagnostic(std::vector<FormatDiagnostic>& out,
                      diag::Severity severity, ByteOffset start,
                      ByteOffset end, std::string message) {
    FormatDiagnostic diagnostic;
    diagnostic.severity = severity;
    diagnostic.startOffset = start;
    diagnostic.endOffset = end;
    diagnostic.message = std::move(message);
    out.push_back(std::move(diagnostic));
}

void reportToEngine(diag::DiagnosticEngine& engine, diag::Severity severity,
                    std::string_view message, ByteOffset start,
                    ByteOffset end, core::FileID fileId) {
    diag::Diagnostic diagnostic(severity, message, kCode);
    if (fileId != core::INVALID_FILE_ID) {
        core::SourceSpan span{fileId, start, end};
        diagnostic.set_span(span);
        diagnostic.add_label(span, {}, diag::LabelStyle::Primary);
    }
    engine.report(std::move(diagnostic));
}

[[nodiscard]] bool detectCrlf(std::string_view source) noexcept {
    std::size_t crlf = 0;
    std::size_t lf = 0;
    for (std::size_t i = 0; i < source.size(); ++i) {
        if (source[i] == '\r' && i + 1 < source.size() &&
            source[i + 1] == '\n') {
            ++crlf;
            ++i;
        } else if (source[i] == '\n') {
            ++lf;
        }
    }
    return crlf > lf;
}

}  // namespace

class Renderer final {
   public:
    Renderer(std::string_view source, const FormatOptions& options,
             const LineMap& lines, std::vector<Element>& elements,
             const ast::AST& tree, SuppressionResult suppressions,
             bool useCrlf)
        : source_(source),
          options_(options),
          lines_(lines),
          elements_(elements),
          tree_(tree),
          suppressions_(std::move(suppressions)),
          useCrlf_(useCrlf),
          out_(options, useCrlf) {}

    [[nodiscard]] std::string render();

   private:
    struct Context {
        TokenTag openTag = TokenTag::T_EOF;
        std::size_t openIndex = 0;
        std::size_t matchIndex = 0;
        GroupInfo::OpenKind kind = GroupInfo::OpenKind::Block;
        bool multiline = false;
        bool indentApplied = false;
        bool empty = false;
        bool eligibleTrailing = false;
        bool colonIsSlice = false;
        std::size_t commaCount = 0;
    };

    enum class PendingBreak : std::uint8_t { None, Newline, AfterBlock };

    // Layout preprocessing.
    void precompute();
    [[nodiscard]] std::size_t prevToken(std::size_t index) const noexcept;
    [[nodiscard]] std::size_t nextToken(std::size_t index) const noexcept;
    [[nodiscard]] bool isGenericOpen(std::size_t index) const;
    [[nodiscard]] GroupInfo::OpenKind classifyBrace(std::size_t index) const;
    [[nodiscard]] GroupInfo::OpenKind classifyParen(std::size_t index) const;
    [[nodiscard]] GroupInfo::OpenKind classifyBracket(std::size_t index) const;
    [[nodiscard]] std::size_t estimateFlatWidth(std::size_t open,
                                                std::size_t close) const;
    [[nodiscard]] bool hasSuppressedInside(std::size_t start,
                                           std::size_t end) const;

    // Main element handlers.
    void renderComment(std::size_t index);
    void renderToken(std::size_t index);
    void renderSuppressed(ByteRange range, std::size_t& index);
    void observeSkipped(std::size_t index);

    // Token categories.
    void handleOpenDelimiter(std::size_t index);
    void handleCloseDelimiter(std::size_t index);
    void handleComma(std::size_t index);
    void handleSemicolon(std::size_t index);
    void handleColon(std::size_t index);

    [[nodiscard]] OperatorInfo classifyOperator(std::size_t index) const;
    [[nodiscard]] bool wantsSpaceBefore(std::size_t index, TokenTag tag,
                                        const OperatorInfo& op) const;
    [[nodiscard]] bool isNextSignificantClose(std::size_t index) const;
    [[nodiscard]] std::size_t previousSignificantElement(
        std::size_t index) const;
    [[nodiscard]] std::size_t estimateNextOperandWidth(
        std::size_t index) const;
    [[nodiscard]] bool shouldWrapBeforeOperator(std::size_t index) const;

    // Whitespace and line management.
    void prepareBeforeToken(std::size_t index);
    void updateAfterToken(std::size_t index, bool unary = false,
                          bool closureOpen = false,
                          bool closureClose = false,
                          bool genericOpenFlag = false,
                          bool genericCloseFlag = false,
                          bool inlineBrace = false, bool blockClose = false,
                          bool colonSlice = false);
    void flushPendingBreak(bool allowBlank);
    void requestBreak(PendingBreak kind = PendingBreak::Newline);
    void maybePreserveBlankLine(const Element& element);
    void beginContinuation();
    void endContinuation();
    void writeCommentRaw(const Element& element);
    void writeMultilineBlockComment(const Element& element);
    void maybeSpaceBeforeOpenBrace(const Element& element);

    [[nodiscard]] Context* topContext() noexcept;
    [[nodiscard]] const Context* topContext() const noexcept;
    [[nodiscard]] bool inParenContext() const noexcept;
    [[nodiscard]] bool inBracketContext() const noexcept;
    [[nodiscard]] bool inSliceContext() const noexcept;
    [[nodiscard]] bool inBlockContext() const noexcept;
    [[nodiscard]] bool atTopLevelBlockContext() const noexcept;
    [[nodiscard]] bool nextIsLineCommentSameLine(std::size_t index) const;

    std::string_view source_;
    const FormatOptions& options_;
    const LineMap& lines_;
    std::vector<Element>& elements_;
    const ast::AST& tree_;
    SuppressionResult suppressions_;
    bool useCrlf_ = false;
    AutoIndentingStream out_;

    std::vector<GroupInfo> groups_;
    std::vector<unsigned char> genericOpen_;
    std::vector<Context> stack_;

    std::size_t rangeIndex_ = 0;
    std::size_t prevTokenIndex_ = static_cast<std::size_t>(-1);
    TokenTag prevTag_ = TokenTag::T_EOF;
    bool hasPrevToken_ = false;
    bool prevUnaryPrefix_ = false;
    bool prevClosureOpen_ = false;
    bool prevClosureClose_ = false;
    bool prevGenericOpen_ = false;
    bool prevGenericClose_ = false;
    bool prevInlineBraceOpen_ = false;
    bool prevColonWasSlice_ = false;
    bool prevInlineComment_ = false;
    bool prevWasBlockClose_ = false;
    bool hasPreviousElement_ = false;
    std::uint32_t lastSourceEndLine_ = 0;
    std::uint32_t lastTokenSourceEndLine_ = 0;
    std::size_t lastRenderedElement_ = static_cast<std::size_t>(-1);

    PendingBreak pending_ = PendingBreak::None;
    bool pendingBlank_ = false;
    bool continuationActive_ = false;
    bool inClosureBars_ = false;
    int genericDepth_ = 0;
    bool outputHasContent_ = false;
};

std::size_t Renderer::prevToken(std::size_t index) const noexcept {
    while (index > 0) {
        --index;
        if (index < elements_.size() &&
            elements_[index].kind == Element::Kind::Token) {
            return index;
        }
    }
    return static_cast<std::size_t>(-1);
}

std::size_t Renderer::nextToken(std::size_t index) const noexcept {
    for (std::size_t i = index + 1; i < elements_.size(); ++i) {
        if (elements_[i].kind == Element::Kind::Token) {
            return i;
        }
    }
    return static_cast<std::size_t>(-1);
}

bool Renderer::isGenericOpen(std::size_t index) const {
    if (index >= elements_.size() || index >= genericOpen_.size() ||
        !genericOpen_[index]) {
        return false;
    }
    const Element& open = elements_[index];
    const std::size_t prev = prevToken(index);
    if (prev != static_cast<std::size_t>(-1) &&
        elements_[prev].end != open.start) {
        return false;
    }
    return open.tag == TokenTag::T_LT;
}

bool Renderer::hasSuppressedInside(std::size_t start,
                                   std::size_t end) const {
    for (const ByteRange& range : suppressions_.ranges) {
        if (range.start < end && range.end > start) {
            return true;
        }
    }
    return false;
}

std::size_t Renderer::estimateFlatWidth(std::size_t open,
                                        std::size_t close) const {
    std::size_t width = 0;
    TokenTag previous = TokenTag::T_EOF;
    bool hasPrevious = false;
    for (std::size_t i = open; i <= close && i < elements_.size(); ++i) {
        const Element& element = elements_[i];
        if (element.kind == Element::Kind::Comment) {
            if (hasPrevious) {
                width += 1;
            }
            const std::size_t newline = element.text.find('\n');
            width += displayWidth(
                element.text.substr(
                    0, newline == std::string_view::npos ? element.text.size()
                                                         : newline),
                options_.indentWidth);
            hasPrevious = true;
            previous = TokenTag::T_EOF;
            continue;
        }
        const TokenTag tag = element.tag;
        if (hasPrevious) {
            const bool suppressBefore =
                tag == TokenTag::T_COMMA || tag == TokenTag::T_SEMI ||
                tag == TokenTag::T_COLON || tag == TokenTag::T_COLONCOLON ||
                tag == TokenTag::T_DOT || tag == TokenTag::T_DOTDOT ||
                tag == TokenTag::T_QUESTION || tag == TokenTag::T_RPAREN ||
                tag == TokenTag::T_RBRACKET || tag == TokenTag::T_RCURLY;
            const bool suppressAfterPrev =
                previous == TokenTag::T_LPAREN ||
                previous == TokenTag::T_LBRACKET ||
                previous == TokenTag::T_LCURLY ||
                previous == TokenTag::T_DOT ||
                previous == TokenTag::T_COLONCOLON ||
                previous == TokenTag::T_DOTDOT ||
                previous == TokenTag::T_QUESTION ||
                previous == TokenTag::T_NOT ||
                previous == TokenTag::T_BITNOT;
            if (!suppressBefore && !suppressAfterPrev) {
                width += 1;
            }
        }
        width += displayWidth(element.text, options_.indentWidth);
        previous = tag;
        hasPrevious = true;
    }
    return width;
}

void Renderer::precompute() {
    const std::size_t count = elements_.size();
    groups_.assign(count, {});
    genericOpen_.assign(count, 0);

    // Match delimiters over tokens.
    std::vector<std::pair<TokenTag, std::size_t>> delimiterStack;
    for (std::size_t i = 0; i < count; ++i) {
        if (elements_[i].kind != Element::Kind::Token) {
            continue;
        }
        const TokenTag tag = elements_[i].tag;
        if (isOpenDelimiter(tag)) {
            delimiterStack.emplace_back(tag, i);
        } else if (isCloseDelimiter(tag)) {
            if (!delimiterStack.empty()) {
                const auto [openTag, openIndex] = delimiterStack.back();
                if (matchingClose(openTag) == tag) {
                    delimiterStack.pop_back();
                    groups_[openIndex].isOpen = true;
                    groups_[openIndex].tag = openTag;
                    groups_[openIndex].match = i;
                    groups_[i].match = openIndex;
                }
            }
        }
    }

    // Detect generic argument/parameter lists using parser-compatible
    // adjacency and lookahead rules.
    for (std::size_t i = 0; i < count; ++i) {
        if (elements_[i].kind != Element::Kind::Token ||
            elements_[i].tag != TokenTag::T_LT) {
            continue;
        }
        const std::size_t prev = prevToken(i);
        if (prev == static_cast<std::size_t>(-1) ||
            elements_[prev].end != elements_[i].start) {
            continue;
        }
        std::size_t cursor = i + 1;
        int depth = 1;
        std::size_t scanned = 0;
        bool valid = false;
        while (cursor < count && scanned < 128) {
            const Element& element = elements_[cursor];
            if (element.kind == Element::Kind::Comment) {
                ++cursor;
                continue;
            }
            const TokenTag tag = element.tag;
            switch (tag) {
                case TokenTag::T_LT:
                    ++depth;
                    break;
                case TokenTag::T_GT:
                    --depth;
                    break;
                case TokenTag::T_SHR:
                    depth -= 2;
                    break;
                case TokenTag::T_IDENT:
                case TokenTag::T_SELF:
                case TokenTag::T_INTLIT:
                case TokenTag::T_STRLIT:
                case TokenTag::T_CHARLIT:
                case TokenTag::T_COMMA:
                case TokenTag::T_COLONCOLON:
                case TokenTag::T_DOT:
                case TokenTag::T_DOTDOT:
                case TokenTag::T_LBRACKET:
                case TokenTag::T_RBRACKET:
                case TokenTag::T_LPAREN:
                case TokenTag::T_RPAREN:
                case TokenTag::T_MUL:
                case TokenTag::T_BITAND:
                case TokenTag::T_QUESTION:
                case TokenTag::T_CONST:
                    break;
                default:
                    cursor = count;
                    break;
            }
            if (cursor >= count) {
                break;
            }
            ++scanned;
            if (depth <= 0) {
                const std::size_t next = nextToken(cursor);
                const TokenTag after =
                    next == static_cast<std::size_t>(-1)
                        ? TokenTag::T_EOF
                        : elements_[next].tag;
                valid = after == TokenTag::T_LPAREN ||
                        after == TokenTag::T_LCURLY ||
                        after == TokenTag::T_LBRACKET ||
                        after == TokenTag::T_COLONCOLON ||
                        after == TokenTag::T_DOT ||
                        after == TokenTag::T_SEMI ||
                        after == TokenTag::T_COMMA ||
                        after == TokenTag::T_COLON ||
                        after == TokenTag::T_ASSIGN ||
                        after == TokenTag::T_COLONEQ ||
                        after == TokenTag::T_EQ ||
                        after == TokenTag::T_NEQ ||
                        after == TokenTag::T_LT ||
                        after == TokenTag::T_GT ||
                        after == TokenTag::T_LTEQ ||
                        after == TokenTag::T_GTEQ ||
                        after == TokenTag::T_ARROW ||
                        after == TokenTag::T_FATARROW ||
                        after == TokenTag::T_QUESTION ||
                        after == TokenTag::T_PLUS ||
                        after == TokenTag::T_MINUS ||
                        after == TokenTag::T_MUL ||
                        after == TokenTag::T_DIV ||
                        after == TokenTag::T_MOD ||
                        after == TokenTag::T_ANDAND ||
                        after == TokenTag::T_OROR ||
                        after == TokenTag::T_BITAND ||
                        after == TokenTag::T_BITOR ||
                        after == TokenTag::T_XOR ||
                        after == TokenTag::T_RPAREN ||
                        after == TokenTag::T_RBRACKET ||
                        after == TokenTag::T_RCURLY ||
                        after == TokenTag::T_EOF;
                break;
            }
            ++cursor;
        }
        if (valid) {
            genericOpen_[i] = 1;
        }
    }

    // Fill group statistics and classify open delimiters.
    for (std::size_t i = 0; i < count; ++i) {
        GroupInfo& info = groups_[i];
        if (!info.isOpen) {
            continue;
        }
        const std::size_t close = info.match;
        bool hasAnyInside = false;
        for (std::size_t k = i + 1; k < close && k < count; ++k) {
            if (elements_[k].kind == Element::Kind::Comment ||
                elements_[k].kind == Element::Kind::Token) {
                hasAnyInside = true;
                break;
            }
        }
        info.empty = !hasAnyInside;

        int depth = 0;
        for (std::size_t k = i + 1; k < close && k < count; ++k) {
            const Element& element = elements_[k];
            if (element.kind == Element::Kind::Comment) {
                if (element.commentKind == CommentKind::Line ||
                    element.commentKind == CommentKind::DocLine ||
                    element.startLine != element.endLine ||
                    element.lineStartOnly) {
                    info.hasLineBreakingComment = true;
                }
                continue;
            }
            const TokenTag tag = element.tag;
            if (isOpenDelimiter(tag)) {
                ++depth;
            } else if (isCloseDelimiter(tag)) {
                if (depth > 0) {
                    --depth;
                }
                continue;
            }
            if (depth != 0) {
                continue;
            }
            if (tag == TokenTag::T_COMMA) {
                info.hasTopLevelComma = true;
                ++info.commaCount;
            } else if (tag == TokenTag::T_SEMI) {
                info.hasTopLevelSemicolon = true;
            } else if (tag == TokenTag::T_FATARROW) {
                info.hasTopLevelArrow = true;
            }
        }
        info.originalMultiline =
            !info.empty &&
            (elements_[i].endLine != elements_[close].startLine);
        info.flatWidth = estimateFlatWidth(i, close);

        if (info.tag == TokenTag::T_LCURLY) {
            info.kind = classifyBrace(i);
        } else if (info.tag == TokenTag::T_LPAREN) {
            info.kind = classifyParen(i);
        } else if (info.tag == TokenTag::T_LBRACKET) {
            info.kind = classifyBracket(i);
        }

        switch (info.kind) {
            case GroupInfo::OpenKind::Paren:
            case GroupInfo::OpenKind::TupleParen:
            case GroupInfo::OpenKind::Bracket:
            case GroupInfo::OpenKind::ArrayBracket:
            case GroupInfo::OpenKind::BraceInit:
                info.eligibleTrailing = true;
                break;
            case GroupInfo::OpenKind::AggregateBlock:
                info.eligibleTrailing = true;
                break;
            default:
                info.eligibleTrailing = false;
                break;
        }
    }
}

GroupInfo::OpenKind Renderer::classifyBrace(std::size_t index) const {
    const std::size_t prev = prevToken(index);
    if (prev == static_cast<std::size_t>(-1)) {
        return GroupInfo::OpenKind::Block;
    }
    const TokenTag prevTag = elements_[prev].tag;
    if (prevTag == TokenTag::T_COLONCOLON) {
        return GroupInfo::OpenKind::ImportList;
    }
    bool foundBlockKeyword = false;
    bool foundAggregate = false;
    bool foundSwitch = false;
    bool sawHeaderToken = false;
    std::size_t cursor = prev;
    while (cursor != static_cast<std::size_t>(-1)) {
        const Element& element = elements_[cursor];
        if (element.kind != Element::Kind::Token) {
            cursor = prevToken(cursor);
            continue;
        }
        const TokenTag tag = element.tag;
        if (tag == TokenTag::T_LCURLY || tag == TokenTag::T_RCURLY ||
            tag == TokenTag::T_SEMI) {
            break;
        }
        if (tag == TokenTag::T_RPAREN || tag == TokenTag::T_RBRACKET) {
            const std::size_t open = groups_[cursor].match;
            if (open < cursor && open < elements_.size()) {
                sawHeaderToken = true;
                cursor = prevToken(open);
                continue;
            }
        }
        sawHeaderToken = true;
        if (isBlockHeaderKeyword(tag)) {
            foundBlockKeyword = true;
            if (isAggregateKeyword(tag)) {
                foundAggregate = true;
            }
            if (tag == TokenTag::T_SWITCH || tag == TokenTag::T_MATCH) {
                foundSwitch = true;
            }
        }
        cursor = prevToken(cursor);
    }

    if (foundSwitch) {
        return GroupInfo::OpenKind::SwitchBlock;
    }
    if (foundBlockKeyword) {
        return foundAggregate ? GroupInfo::OpenKind::AggregateBlock
                              : GroupInfo::OpenKind::Block;
    }
    if (prevTag == TokenTag::T_RPAREN || prevTag == TokenTag::T_OROR ||
        prevTag == TokenTag::T_BITOR || prevTag == TokenTag::T_FATARROW) {
        return GroupInfo::OpenKind::Block;
    }

    // Inspect the brace body for statement/arm markers before treating it as
    // a struct/aggregate initializer.
    const GroupInfo& self = groups_[index];
    if (self.match < elements_.size()) {
        const std::size_t close = self.match;
        int depth = 0;
        for (std::size_t k = index + 1; k < close; ++k) {
            if (elements_[k].kind != Element::Kind::Token) {
                continue;
            }
            const TokenTag tag = elements_[k].tag;
            if (isOpenDelimiter(tag)) {
                ++depth;
            } else if (isCloseDelimiter(tag)) {
                if (depth > 0) {
                    --depth;
                }
            } else if (depth == 0) {
                if (tag == TokenTag::T_SEMI || tag == TokenTag::T_FATARROW) {
                    return GroupInfo::OpenKind::Block;
                }
            }
        }
    }

    if (!sawHeaderToken) {
        return GroupInfo::OpenKind::Block;
    }
    if (prevTag == TokenTag::T_ASSIGN || prevTag == TokenTag::T_COLONEQ ||
        prevTag == TokenTag::T_LPAREN || prevTag == TokenTag::T_LBRACKET ||
        prevTag == TokenTag::T_COMMA || prevTag == TokenTag::T_COLON ||
        prevTag == TokenTag::T_RETURN) {
        return GroupInfo::OpenKind::BraceInit;
    }
    if (canEndExpression(prevTag) || prevTag == TokenTag::T_GT) {
        return GroupInfo::OpenKind::BraceInit;
    }
    return GroupInfo::OpenKind::BraceInit;
}

GroupInfo::OpenKind Renderer::classifyParen(std::size_t index) const {
    const GroupInfo& info = groups_[index];
    const std::size_t prev = prevToken(index);
    if (prev == static_cast<std::size_t>(-1)) {
        return info.hasTopLevelComma ? GroupInfo::OpenKind::TupleParen
                                     : GroupInfo::OpenKind::GroupingParen;
    }
    const TokenTag prevTag = elements_[prev].tag;
    if (isControlKeyword(prevTag)) {
        return GroupInfo::OpenKind::ControlParen;
    }
    if (prevTag == TokenTag::T_FUNC) {
        return GroupInfo::OpenKind::FunctionTypeParen;
    }
    if (prevTag == TokenTag::T_IDENT || prevTag == TokenTag::T_SELF ||
        prevTag == TokenTag::T_RPAREN || prevTag == TokenTag::T_RBRACKET ||
        prevTag == TokenTag::T_QUESTION || prevTag == TokenTag::T_GT ||
        prevTag == TokenTag::T_SHR) {
        return GroupInfo::OpenKind::Paren;
    }
    return info.hasTopLevelComma ? GroupInfo::OpenKind::TupleParen
                                 : GroupInfo::OpenKind::GroupingParen;
}

GroupInfo::OpenKind Renderer::classifyBracket(std::size_t index) const {
    const GroupInfo& info = groups_[index];
    const std::size_t prev = prevToken(index);
    if (prev != static_cast<std::size_t>(-1)) {
        const TokenTag prevTag = elements_[prev].tag;
        if (canEndExpression(prevTag) || prevTag == TokenTag::T_GT) {
            return GroupInfo::OpenKind::Bracket;
        }
    }
    if (info.hasTopLevelComma) {
        return GroupInfo::OpenKind::ArrayBracket;
    }
    return GroupInfo::OpenKind::Bracket;
}

Renderer::Context* Renderer::topContext() noexcept {
    return stack_.empty() ? nullptr : &stack_.back();
}

const Renderer::Context* Renderer::topContext() const noexcept {
    return stack_.empty() ? nullptr : &stack_.back();
}

bool Renderer::inParenContext() const noexcept {
    const Context* ctx = topContext();
    if (ctx == nullptr) {
        return false;
    }
    return ctx->openTag == TokenTag::T_LPAREN;
}

bool Renderer::inBracketContext() const noexcept {
    const Context* ctx = topContext();
    if (ctx == nullptr) {
        return false;
    }
    return ctx->openTag == TokenTag::T_LBRACKET;
}

bool Renderer::inSliceContext() const noexcept {
    return inBracketContext();
}

bool Renderer::inBlockContext() const noexcept {
    const Context* ctx = topContext();
    if (ctx == nullptr) {
        return false;
    }
    return ctx->openTag == TokenTag::T_LCURLY;
}

bool Renderer::atTopLevelBlockContext() const noexcept {
    const Context* ctx = topContext();
    if (ctx == nullptr) {
        return false;
    }
    return ctx->openTag == TokenTag::T_LCURLY;
}

void Renderer::requestBreak(PendingBreak kind) {
    if (kind == PendingBreak::AfterBlock) {
        pending_ = PendingBreak::AfterBlock;
        return;
    }
    if (pending_ != PendingBreak::AfterBlock) {
        pending_ = PendingBreak::Newline;
    } else {
        pending_ = PendingBreak::Newline;
    }
    pendingBlank_ = false;
}

void Renderer::prepareBeforeToken(std::size_t index) {
    const Element& element = elements_[index];
    const TokenTag tag = element.tag;
    const bool closing = isCloseDelimiter(tag);
    if (pending_ == PendingBreak::AfterBlock) {
        const bool sameLine =
            prevWasBlockClose_ &&
            (tag == TokenTag::T_ELSE || tag == TokenTag::T_SEMI ||
             tag == TokenTag::T_COMMA || tag == TokenTag::T_RPAREN ||
             tag == TokenTag::T_RBRACKET || tag == TokenTag::T_RCURLY ||
             tag == TokenTag::T_DOT || tag == TokenTag::T_COLONCOLON ||
             tag == TokenTag::T_QUESTION || tag == TokenTag::T_LPAREN ||
             tag == TokenTag::T_LBRACKET);
        if (sameLine) {
            pending_ = PendingBreak::None;
            pendingBlank_ = false;
        } else {
            flushPendingBreak(true);
        }
    } else if (pending_ == PendingBreak::Newline) {
        if (!closing) {
            flushPendingBreak(true);
        }
    }
    if (pending_ == PendingBreak::None && out_.atLineStart() && !closing) {
        maybePreserveBlankLine(element);
    }
}

void Renderer::updateAfterToken(std::size_t index, bool unary,
                                bool closureOpen, bool closureClose,
                                bool genericOpenFlag, bool genericCloseFlag,
                                bool inlineBrace, bool blockClose,
                                bool colonSlice) {
    prevTokenIndex_ = index;
    prevTag_ = elements_[index].tag;
    hasPrevToken_ = true;
    prevUnaryPrefix_ = unary;
    prevClosureOpen_ = closureOpen;
    prevClosureClose_ = closureClose;
    prevGenericOpen_ = genericOpenFlag;
    prevGenericClose_ = genericCloseFlag;
    prevInlineBraceOpen_ = inlineBrace;
    prevColonWasSlice_ = colonSlice;
    prevInlineComment_ = false;
    prevWasBlockClose_ = blockClose;
    lastSourceEndLine_ = elements_[index].endLine;
    lastTokenSourceEndLine_ = elements_[index].endLine;
    lastRenderedElement_ = index;
    outputHasContent_ = true;
}

void Renderer::flushPendingBreak(bool allowBlank) {
    if (pending_ == PendingBreak::None) {
        return;
    }
    if (!out_.atLineStart()) {
        out_.newline();
    }
    if (allowBlank && pendingBlank_) {
        out_.blankLine();
    }
    pending_ = PendingBreak::None;
    pendingBlank_ = false;
}

void Renderer::maybePreserveBlankLine(const Element& element) {
    if (element.blankLinesBefore <= 0 || !outputHasContent_ ||
        !out_.atLineStart()) {
        return;
    }
    out_.blankLine();
}

void Renderer::beginContinuation() {
    if (continuationActive_) {
        return;
    }
    out_.indent();
    continuationActive_ = true;
}

void Renderer::endContinuation() {
    if (!continuationActive_) {
        return;
    }
    out_.dedent();
    continuationActive_ = false;
}

void Renderer::maybeSpaceBeforeOpenBrace(const Element& element) {
    (void)element;
    if (out_.atLineStart()) {
        return;
    }
    if (prevTag_ == TokenTag::T_LPAREN ||
        prevTag_ == TokenTag::T_LBRACKET ||
        prevTag_ == TokenTag::T_LCURLY ||
        prevTag_ == TokenTag::T_COLONCOLON || prevTag_ == TokenTag::T_DOT ||
        prevTag_ == TokenTag::T_DOTDOT || prevTag_ == TokenTag::T_QUESTION) {
        return;
    }
    out_.space();
}

void Renderer::writeMultilineBlockComment(const Element& element) {
    // Preserve the first line's comment bytes and relative indentation of
    // continuation lines while normalizing line endings and outer indent.
    std::size_t originalIndent = 0;
    if (element.startLine < lines_.lineCount()) {
        const std::size_t lineStart = lines_.lineStart(element.startLine);
        originalIndent = element.start > lineStart ? element.start - lineStart : 0;
    }
    std::string_view text = element.text;
    std::size_t pos = 0;
    bool first = true;
    while (pos <= text.size()) {
        std::size_t end = pos;
        while (end < text.size() && text[end] != '\r' && text[end] != '\n') {
            ++end;
        }
        std::string_view line = text.substr(pos, end - pos);
        if (first) {
            out_.write(line);
            first = false;
        } else {
            out_.newline();
            std::size_t remove = 0;
            while (remove < line.size() && remove < originalIndent &&
                   (line[remove] == ' ' || line[remove] == '\t')) {
                ++remove;
            }
            line.remove_prefix(remove);
            if (!line.empty()) {
                out_.write(line);
            }
        }
        if (end >= text.size()) {
            break;
        }
        pos = end;
        if (text[pos] == '\r' && pos + 1 < text.size() &&
            text[pos + 1] == '\n') {
            pos += 2;
        } else {
            ++pos;
        }
        if (pos > text.size()) {
            break;
        }
    }
}

void Renderer::writeCommentRaw(const Element& element) {
    if (element.commentKind == CommentKind::Line ||
        element.commentKind == CommentKind::DocLine) {
        out_.write(element.text);
        return;
    }
    if (element.text.find('\n') != std::string_view::npos ||
        element.text.find('\r') != std::string_view::npos) {
        writeMultilineBlockComment(element);
        return;
    }
    out_.write(element.text);
}

void Renderer::renderComment(std::size_t index) {
    const Element& comment = elements_[index];
    if (comment.directive == DirectiveKind::IgnoreFile) {
        // Preserved as a normal comment here; file-level handling occurs
        // before rendering.
    }
    const bool lineComment = comment.commentKind == CommentKind::Line ||
                             comment.commentKind == CommentKind::DocLine;
    bool trailing = comment.isTrailingComment && hasPrevToken_;
    if (trailing && comment.startLine != lastSourceEndLine_) {
        trailing = false;
    }
    if (trailing && pending_ != PendingBreak::None &&
        comment.startLine != lastSourceEndLine_) {
        trailing = false;
    }

    if (trailing) {
        if (!out_.atLineStart()) {
            if (lineComment && pending_ == PendingBreak::None &&
                options_.trailingComma == FormatOptions::TrailingComma::Always) {
                // Place a trailing comma before an attached comment if the
                // following significant token closes a multiline list.
                const std::size_t next = nextToken(index);
                const Context* ctx = topContext();
                if (next != static_cast<std::size_t>(-1) && ctx != nullptr &&
                    ctx->multiline && ctx->eligibleTrailing &&
                    next == ctx->matchIndex && prevTag_ != TokenTag::T_COMMA &&
                    (ctx->kind == GroupInfo::OpenKind::AggregateBlock ||
                     ctx->kind == GroupInfo::OpenKind::BraceInit)) {
                    out_.write(",");
                }
            }
            out_.space();
            writeCommentRaw(comment);
            prevInlineComment_ = false;
            if (lineComment) {
                out_.newline();
                pending_ = PendingBreak::None;
                pendingBlank_ = false;
            } else if (pending_ != PendingBreak::None) {
                // Keep the original pending statement/block line break after
                // an attached block comment.
            } else {
                prevInlineComment_ = true;
            }
        } else {
            writeCommentRaw(comment);
            if (lineComment) {
                out_.newline();
                pending_ = PendingBreak::None;
            } else if (pending_ != PendingBreak::None) {
                // Deferred break remains.
            } else {
                prevInlineComment_ = true;
            }
        }
        lastSourceEndLine_ = comment.endLine;
        outputHasContent_ = true;
        lastRenderedElement_ = index;
        return;
    }

    // Standalone or internally detached comment.
    if (pending_ != PendingBreak::None) {
        flushPendingBreak(false);
    }
    if (!out_.atLineStart()) {
        // A comment originally on its own line after collapsed source; keep
        // it separated rather than gluing it to the preceding token.
        if (!lineComment) {
            out_.newline();
        } else {
            out_.space();
        }
    }
    if (out_.atLineStart()) {
        maybePreserveBlankLine(comment);
        writeCommentRaw(comment);
    } else {
        writeCommentRaw(comment);
    }
    prevInlineComment_ = false;
    outputHasContent_ = true;
    lastSourceEndLine_ = comment.endLine;
    lastRenderedElement_ = index;

    if (lineComment) {
        if (out_.atLineStart()) {
            // Already emitted by a multiline comment writer; avoid creating
            // an extra blank line.
        } else {
            out_.newline();
        }
        pending_ = PendingBreak::None;
        return;
    }

    if (comment.commentKind == CommentKind::Block ||
        comment.commentKind == CommentKind::DocBlock) {
        // Inspect the next element to decide whether to stay inline.
        const bool hasNext = index + 1 < elements_.size();
        if (!hasNext) {
            if (!out_.atLineStart()) {
                out_.newline();
            }
            return;
        }
        const Element& next = elements_[index + 1];
        if (next.startLine == comment.endLine && !next.lineStartOnly) {
            prevInlineComment_ = true;
            return;
        }
        if (!out_.atLineStart()) {
            out_.newline();
        }
    }
}

bool Renderer::isNextSignificantClose(std::size_t index) const {
    const Context* ctx = topContext();
    if (ctx == nullptr) {
        return false;
    }
    const std::size_t next = nextToken(index);
    return next != static_cast<std::size_t>(-1) &&
           next == ctx->matchIndex;
}

std::size_t Renderer::previousSignificantElement(std::size_t index) const {
    std::size_t i = index;
    while (i > 0) {
        --i;
        if (elements_[i].kind == Element::Kind::Token) {
            return i;
        }
    }
    return static_cast<std::size_t>(-1);
}

std::size_t Renderer::estimateNextOperandWidth(std::size_t index) const {
    std::size_t width = 0;
    int depth = 0;
    std::size_t count = 0;
    TokenTag previous = TokenTag::T_EOF;
    bool hasPrevious = false;
    for (std::size_t i = index; i < elements_.size() && count < 24; ++i) {
        const Element& element = elements_[i];
        if (element.kind == Element::Kind::Comment) {
            continue;
        }
        const TokenTag tag = element.tag;
        if (depth == 0 && hasPrevious) {
            if (tag == TokenTag::T_COMMA || tag == TokenTag::T_SEMI ||
                tag == TokenTag::T_RPAREN || tag == TokenTag::T_RBRACKET ||
                tag == TokenTag::T_RCURLY ||
                isBinaryOperatorTag(tag)) {
                break;
            }
        }
        if (isOpenDelimiter(tag)) {
            ++depth;
        } else if (isCloseDelimiter(tag)) {
            if (depth == 0) {
                break;
            }
            --depth;
        }
        if (hasPrevious) {
            const bool noSpace =
                tag == TokenTag::T_COMMA || tag == TokenTag::T_SEMI ||
                tag == TokenTag::T_LPAREN || tag == TokenTag::T_LBRACKET ||
                tag == TokenTag::T_DOT || tag == TokenTag::T_COLONCOLON ||
                previous == TokenTag::T_LPAREN ||
                previous == TokenTag::T_LBRACKET;
            if (!noSpace) {
                width += 1;
            }
        }
        width += displayWidth(element.text, options_.indentWidth);
        previous = tag;
        hasPrevious = true;
        ++count;
    }
    return width;
}

bool Renderer::shouldWrapBeforeOperator(std::size_t index) const {
    if (out_.atLineStart()) {
        return false;
    }
    const Element& element = elements_[index];
    const std::size_t opWidth =
        displayWidth(element.text, options_.indentWidth);
    const std::size_t nextWidth = estimateNextOperandWidth(index + 1);
    const std::size_t needed =
        out_.currentColumn() + 2 + opWidth + 1 + nextWidth;
    if (needed <= options_.lineWidth) {
        return false;
    }
    if (out_.currentColumn() <= static_cast<unsigned>(options_.indentWidth)) {
        return false;
    }
    return true;
}

OperatorInfo Renderer::classifyOperator(std::size_t index) const {
    OperatorInfo info;
    const TokenTag tag = elements_[index].tag;
    const bool havePrev = hasPrevToken_;
    const bool prevCanEnd = havePrev && canEndExpression(prevTag_);

    if (tag == TokenTag::T_NOT || tag == TokenTag::T_BITNOT) {
        info.unaryPrefix = true;
        return info;
    }
    if (tag == TokenTag::T_INC || tag == TokenTag::T_DEC) {
        if (prevCanEnd) {
            info.attachedPostfix = true;
        } else {
            info.unaryPrefix = true;
        }
        return info;
    }
    if (tag == TokenTag::T_PLUS || tag == TokenTag::T_MINUS ||
        tag == TokenTag::T_MUL || tag == TokenTag::T_BITAND) {
        if (!prevCanEnd) {
            info.unaryPrefix = true;
        } else {
            info.binary = true;
        }
        return info;
    }
    if (tag == TokenTag::T_BITOR) {
        if (inClosureBars_) {
            info.closureClose = true;
        } else if (!prevCanEnd) {
            info.closureOpen = true;
        } else {
            info.binary = true;
        }
        return info;
    }
    if (tag == TokenTag::T_OROR) {
        if (!prevCanEnd) {
            info.unaryPrefix = true;
        } else {
            info.binary = true;
        }
        return info;
    }
    if (tag == TokenTag::T_LT) {
        if (isGenericOpen(index) || genericDepth_ > 0) {
            if (isGenericOpen(index)) {
                info.genericOpen = true;
            } else {
                info.binary = true;
            }
        } else {
            info.binary = true;
        }
        return info;
    }
    if (tag == TokenTag::T_GT) {
        if (genericDepth_ > 0) {
            info.genericClose = true;
        } else {
            info.binary = true;
        }
        return info;
    }
    if (tag == TokenTag::T_SHR) {
        if (genericDepth_ > 0) {
            info.genericClose = true;
        } else {
            info.binary = true;
        }
        return info;
    }
    if (isBinaryOperatorTag(tag)) {
        info.binary = true;
    }
    return info;
}

bool Renderer::wantsSpaceBefore(std::size_t index, TokenTag tag,
                                const OperatorInfo& op) const {
    (void)index;
    if (!hasPrevToken_ && !prevInlineComment_) {
        return false;
    }
    if (tag == TokenTag::T_COMMA || tag == TokenTag::T_SEMI ||
        tag == TokenTag::T_COLON || tag == TokenTag::T_COLONCOLON ||
        tag == TokenTag::T_DOT || tag == TokenTag::T_DOTDOT ||
        tag == TokenTag::T_QUESTION || tag == TokenTag::T_RPAREN ||
        tag == TokenTag::T_RBRACKET || tag == TokenTag::T_RCURLY) {
        return false;
    }
    if (prevInlineBraceOpen_) {
        return true;
    }
    if (!hasPrevToken_) {
        return false;
    }
    if (prevTag_ == TokenTag::T_LPAREN ||
        prevTag_ == TokenTag::T_LBRACKET ||
        prevTag_ == TokenTag::T_LCURLY) {
        return false;
    }
    if (op.binary || op.genericOpen || op.genericClose) {
        if (op.genericOpen || op.genericClose) {
            // Generic brackets stay attached; handles are decided by caller.
            return false;
        }
        return true;
    }
    if (op.attachedPostfix || op.closureClose) {
        return false;
    }
    if (op.closureOpen || op.unaryPrefix) {
        if (prevTag_ == TokenTag::T_COMMA || prevTag_ == TokenTag::T_SEMI) {
            return true;
        }
        if (isWordTag(prevTag_)) {
            return true;
        }
        if (isBinaryOperatorTag(prevTag_) && !prevUnaryPrefix_ &&
            !prevClosureOpen_) {
            return true;
        }
        return false;
    }
    if (prevColonWasSlice_) {
        return false;
    }
    if (prevTag_ == TokenTag::T_COLON) {
        return true;
    }
    if (prevGenericOpen_) {
        return false;
    }
    if (prevTag_ == TokenTag::T_DOT || prevTag_ == TokenTag::T_COLONCOLON ||
        prevTag_ == TokenTag::T_DOTDOT || prevTag_ == TokenTag::T_QUESTION) {
        return false;
    }
    if (prevGenericClose_) {
        if (isWordTag(tag)) {
            return true;
        }
        if (op.binary) {
            return true;
        }
        return false;
    }
    if (prevUnaryPrefix_ || prevClosureOpen_) {
        return false;
    }
    if (prevTag_ == TokenTag::T_COMMA || prevTag_ == TokenTag::T_SEMI) {
        return true;
    }
    const bool prevBinary =
        isBinaryOperatorTag(prevTag_) && !prevUnaryPrefix_ &&
        !prevClosureOpen_;
    if (prevBinary) {
        return true;
    }
    if (tag == TokenTag::T_LPAREN) {
        return isControlKeyword(prevTag_);
    }
    if (tag == TokenTag::T_LBRACKET) {
        return !canEndExpression(prevTag_) && prevTag_ != TokenTag::T_RPAREN &&
               prevTag_ != TokenTag::T_RBRACKET &&
               prevTag_ != TokenTag::T_RCURLY && prevTag_ != TokenTag::T_GT;
    }
    if (tag == TokenTag::T_LCURLY) {
        return true;
    }
    if (prevTag_ == TokenTag::T_RPAREN ||
        prevTag_ == TokenTag::T_RBRACKET || prevTag_ == TokenTag::T_RCURLY ||
        prevTag_ == TokenTag::T_GT || prevTag_ == TokenTag::T_SHR) {
        return isWordTag(tag);
    }
    if (isWordTag(prevTag_) && isWordTag(tag)) {
        return true;
    }
    if (prevTag_ == TokenTag::T_ARROW || prevTag_ == TokenTag::T_FATARROW) {
        return true;
    }
    return false;
}

void Renderer::handleOpenDelimiter(std::size_t index) {
    const Element& element = elements_[index];
    const TokenTag tag = element.tag;
    const GroupInfo& info = groups_[index];

    if (tag == TokenTag::T_LCURLY) {
        GroupInfo::OpenKind kind = info.isOpen ? info.kind
                                               : GroupInfo::OpenKind::Block;
        if (kind == GroupInfo::OpenKind::Block ||
            kind == GroupInfo::OpenKind::AggregateBlock ||
            kind == GroupInfo::OpenKind::SwitchBlock) {
            const bool empty = info.isOpen ? info.empty : false;
            if (options_.braceStyle == FormatOptions::BraceStyle::NextLine &&
                !out_.atLineStart()) {
                out_.newline();
            } else if (!out_.atLineStart()) {
                maybeSpaceBeforeOpenBrace(element);
            }
            out_.write(element.text);
            Context ctx;
            ctx.openTag = tag;
            ctx.openIndex = index;
            ctx.matchIndex = info.match;
            ctx.kind = kind;
            ctx.multiline = !empty;
            ctx.indentApplied = !empty;
            ctx.empty = empty;
            ctx.eligibleTrailing = info.eligibleTrailing;
            stack_.push_back(ctx);
            if (!empty) {
                out_.indent();
                requestBreak(PendingBreak::Newline);
            }
            updateAfterToken(index);
            return;
        }

        // Struct initializer or import selection list.
        bool multiline = false;
        if (info.isOpen && !info.empty) {
            const std::size_t indentCols =
                static_cast<std::size_t>(out_.indentLevel()) *
                options_.indentWidth;
            const std::size_t baseColumn =
                out_.atLineStart()
                    ? indentCols
                    : static_cast<std::size_t>(out_.currentColumn());
            const bool exceeds =
                baseColumn + info.flatWidth > options_.lineWidth;
            multiline = info.hasLineBreakingComment ||
                        info.originalMultiline || exceeds;
        }
        if (kind == GroupInfo::OpenKind::BraceInit &&
            !out_.atLineStart()) {
            if (prevInlineComment_) {
                out_.space();
            } else {
                maybeSpaceBeforeOpenBrace(element);
            }
        }
        out_.write(element.text);
        Context ctx;
        ctx.openTag = tag;
        ctx.openIndex = index;
        ctx.matchIndex = info.match;
        ctx.kind = kind;
        ctx.multiline = multiline;
        ctx.indentApplied = multiline;
        ctx.empty = info.isOpen ? info.empty : false;
        ctx.eligibleTrailing = info.eligibleTrailing;
        stack_.push_back(ctx);
        if (multiline) {
            out_.indent();
            requestBreak(PendingBreak::Newline);
        }
        const bool inlineBrace =
            !multiline && !ctx.empty &&
            kind == GroupInfo::OpenKind::BraceInit;
        updateAfterToken(index, false, false, false, false, false,
                         inlineBrace);
        return;
    }

    // Parenthesis or bracket.
    if (!out_.atLineStart()) {
        if (prevInlineComment_) {
            out_.space();
        } else if (wantsSpaceBefore(index, tag, OperatorInfo{})) {
            out_.space();
        }
    }
    out_.write(element.text);

    bool multiline = false;
    if (info.isOpen && !info.empty) {
        const std::size_t openWidth =
            displayWidth(element.text, options_.indentWidth);
        const std::size_t contentWidth =
            info.flatWidth > openWidth ? info.flatWidth - openWidth
                                       : info.flatWidth;
        const std::size_t indentCols =
            static_cast<std::size_t>(out_.indentLevel()) *
            options_.indentWidth;
        const std::size_t baseColumn =
            out_.atLineStart() ? indentCols
                               : static_cast<std::size_t>(
                                     out_.currentColumn()) - openWidth;
        // Include any suffix that will sit on the closing delimiter's line
        // (for example a return type after a parameter list) so the decision
        // respects the requested overall line width.
        std::size_t suffixWidth = 0;
        if (info.isOpen) {
            const std::size_t close = info.match;
            const std::uint32_t closeLine =
                close < elements_.size() ? elements_[close].endLine : 0;
            TokenTag previous = TokenTag::T_EOF;
            bool hasPrevious = false;
            for (std::size_t k = close + 1; k < elements_.size(); ++k) {
                const Element& next = elements_[k];
                if (next.startLine != closeLine) {
                    break;
                }
                if (next.kind == Element::Kind::Comment) {
                    continue;
                }
                if (next.tag == TokenTag::T_LCURLY ||
                    next.tag == TokenTag::T_SEMI) {
                    suffixWidth += 2;
                    break;
                }
                if (!hasPrevious) {
                    switch (next.tag) {
                        case TokenTag::T_LPAREN:
                        case TokenTag::T_LBRACKET:
                        case TokenTag::T_DOT:
                        case TokenTag::T_COLONCOLON:
                        case TokenTag::T_DOTDOT:
                        case TokenTag::T_QUESTION:
                        case TokenTag::T_COMMA:
                            break;
                        default:
                            suffixWidth += 1;
                            break;
                    }
                }
                const bool noSpace =
                    hasPrevious &&
                    (next.tag == TokenTag::T_COMMA ||
                     next.tag == TokenTag::T_RPAREN ||
                     next.tag == TokenTag::T_RBRACKET ||
                     next.tag == TokenTag::T_DOT ||
                     next.tag == TokenTag::T_COLONCOLON ||
                     previous == TokenTag::T_LPAREN ||
                     previous == TokenTag::T_LBRACKET);
                if (hasPrevious && !noSpace) {
                    suffixWidth += 1;
                }
                suffixWidth += displayWidth(next.text, options_.indentWidth);
                previous = next.tag;
                hasPrevious = true;
            }
        }
        const bool exceeds =
            baseColumn + openWidth + contentWidth + suffixWidth >
            options_.lineWidth;
        const bool listLike =
            info.kind == GroupInfo::OpenKind::Paren ||
            info.kind == GroupInfo::OpenKind::FunctionTypeParen ||
            info.kind == GroupInfo::OpenKind::TupleParen ||
            info.kind == GroupInfo::OpenKind::ArrayBracket ||
            info.hasTopLevelComma;
        if (info.hasLineBreakingComment) {
            multiline = true;
        } else if (info.originalMultiline && listLike) {
            multiline = true;
        } else if (exceeds) {
            multiline = true;
        }
    }

    Context ctx;
    ctx.openTag = tag;
    ctx.openIndex = index;
    ctx.matchIndex = info.match;
    ctx.kind = info.isOpen ? info.kind : GroupInfo::OpenKind::Paren;
    ctx.multiline = multiline;
    ctx.indentApplied = multiline;
    ctx.empty = info.isOpen ? info.empty : false;
    ctx.eligibleTrailing = info.eligibleTrailing;
    stack_.push_back(ctx);
    if (multiline) {
        out_.indent();
        requestBreak(PendingBreak::Newline);
    }
    updateAfterToken(index);
}

void Renderer::handleCloseDelimiter(std::size_t index) {
    const Element& element = elements_[index];
    if (stack_.empty()) {
        out_.write(element.text);
        updateAfterToken(index);
        return;
    }
    Context ctx = stack_.back();
    stack_.pop_back();

    const bool blockLike =
        ctx.kind == GroupInfo::OpenKind::Block ||
        ctx.kind == GroupInfo::OpenKind::AggregateBlock ||
        ctx.kind == GroupInfo::OpenKind::SwitchBlock;

    if (blockLike) {
        if (ctx.empty) {
            out_.write(element.text);
            updateAfterToken(index, false, false, false, false, false, false,
                             true);
            pending_ = PendingBreak::AfterBlock;
            pendingBlank_ = false;
            return;
        }
        if (ctx.kind == GroupInfo::OpenKind::AggregateBlock &&
            ctx.eligibleTrailing &&
            options_.trailingComma == FormatOptions::TrailingComma::Always) {
            const std::size_t prevSig = previousSignificantElement(index);
            if (prevSig != static_cast<std::size_t>(-1)) {
                const TokenTag prevTag = elements_[prevSig].tag;
                if (prevTag != TokenTag::T_COMMA &&
                    prevTag != TokenTag::T_RCURLY &&
                    prevTag != TokenTag::T_SEMI && !out_.atLineStart()) {
                    out_.write(",");
                }
            }
        }
        endContinuation();
        if (pending_ != PendingBreak::None) {
            flushPendingBreak(false);
        }
        if (!out_.atLineStart()) {
            out_.newline();
        }
        if (ctx.indentApplied) {
            out_.dedent();
        }
        out_.write(element.text);
        pending_ = PendingBreak::AfterBlock;
        pendingBlank_ = false;
        updateAfterToken(index, false, false, false, false, false, false,
                         true);
        return;
    }

    if (ctx.multiline) {
        if (ctx.eligibleTrailing &&
            options_.trailingComma == FormatOptions::TrailingComma::Always) {
            const std::size_t prevSig = previousSignificantElement(index);
            if (prevSig != static_cast<std::size_t>(-1) &&
                elements_[prevSig].tag != TokenTag::T_COMMA &&
                !out_.atLineStart()) {
                out_.write(",");
            }
        }
        endContinuation();
        if (pending_ != PendingBreak::None) {
            flushPendingBreak(false);
        }
        if (!out_.atLineStart()) {
            out_.newline();
        }
        if (ctx.indentApplied) {
            out_.dedent();
        }
        out_.write(element.text);
        updateAfterToken(index);
        return;
    }

    if (ctx.kind == GroupInfo::OpenKind::BraceInit && !ctx.empty) {
        out_.space();
    }
    out_.write(element.text);
    updateAfterToken(index);
}

void Renderer::handleComma(std::size_t index) {
    const Element& element = elements_[index];
    Context* ctx = topContext();
    const bool trailing = ctx != nullptr && isNextSignificantClose(index);
    if (trailing && options_.trailingComma == FormatOptions::TrailingComma::Never &&
        ctx->eligibleTrailing &&
        !(ctx->kind == GroupInfo::OpenKind::TupleParen &&
          ctx->commaCount == 0)) {
        // Remove an optional trailing comma. Keep the original token state so
        // spacing before the closing delimiter remains attached.
        updateAfterToken(index);
        return;
    }
    out_.write(element.text);
    if (ctx != nullptr) {
        ++ctx->commaCount;
        const bool breaksList =
            ctx->multiline && ctx->kind != GroupInfo::OpenKind::Block;
        if (breaksList) {
            endContinuation();
            requestBreak(PendingBreak::Newline);
        }
    }
    updateAfterToken(index);
}

void Renderer::handleSemicolon(std::size_t index) {
    const Element& element = elements_[index];
    out_.write(element.text);
    if (!inParenContext()) {
        endContinuation();
        requestBreak(PendingBreak::Newline);
    }
    updateAfterToken(index);
}

void Renderer::handleColon(std::size_t index) {
    const Element& element = elements_[index];
    out_.write(element.text);
    const bool slice = inSliceContext();
    updateAfterToken(index, false, false, false, false, false, false, false,
                     slice);
}

void Renderer::renderToken(std::size_t index) {
    const Element& element = elements_[index];
    const TokenTag tag = element.tag;
    prepareBeforeToken(index);

    switch (tag) {
        case TokenTag::T_LCURLY:
        case TokenTag::T_LPAREN:
        case TokenTag::T_LBRACKET:
            handleOpenDelimiter(index);
            return;
        case TokenTag::T_RCURLY:
        case TokenTag::T_RPAREN:
        case TokenTag::T_RBRACKET:
            handleCloseDelimiter(index);
            return;
        case TokenTag::T_COMMA:
            handleComma(index);
            return;
        case TokenTag::T_SEMI:
            handleSemicolon(index);
            return;
        case TokenTag::T_COLON:
            handleColon(index);
            return;
        default:
            break;
    }

    const OperatorInfo op = classifyOperator(index);

    bool wrapCandidate = false;
    if (op.binary && !out_.atLineStart()) {
        switch (tag) {
            case TokenTag::T_PLUS:
            case TokenTag::T_MINUS:
            case TokenTag::T_MUL:
            case TokenTag::T_DIV:
            case TokenTag::T_MOD:
            case TokenTag::T_EQ:
            case TokenTag::T_NEQ:
            case TokenTag::T_LT:
            case TokenTag::T_GT:
            case TokenTag::T_LTEQ:
            case TokenTag::T_GTEQ:
            case TokenTag::T_ANDAND:
            case TokenTag::T_OROR:
            case TokenTag::T_BITAND:
            case TokenTag::T_BITOR:
            case TokenTag::T_XOR:
            case TokenTag::T_SHL:
            case TokenTag::T_SHR:
                wrapCandidate = true;
                break;
            default:
                break;
        }
    }
    if (wrapCandidate && shouldWrapBeforeOperator(index)) {
        beginContinuation();
        out_.newline();
        pending_ = PendingBreak::None;
        pendingBlank_ = false;
    }

    if (!out_.atLineStart()) {
        bool space = false;
        if (prevInlineComment_) {
            space = tag != TokenTag::T_DOT &&
                    tag != TokenTag::T_COLONCOLON &&
                    tag != TokenTag::T_DOTDOT &&
                    tag != TokenTag::T_QUESTION &&
                    tag != TokenTag::T_COLON;
            if (space) {
                out_.space();
            }
        } else if (wantsSpaceBefore(index, tag, op)) {
            out_.space();
        }
    }

    out_.write(element.text);

    if (op.genericOpen) {
        ++genericDepth_;
    } else if (op.genericClose) {
        genericDepth_ -= (tag == TokenTag::T_SHR) ? 2 : 1;
        if (genericDepth_ < 0) {
            genericDepth_ = 0;
        }
    }
    if (op.closureOpen) {
        inClosureBars_ = true;
    } else if (op.closureClose) {
        inClosureBars_ = false;
    }

    updateAfterToken(index, op.unaryPrefix,
                     op.closureOpen ||
                         (op.unaryPrefix && tag == TokenTag::T_OROR),
                     op.closureClose, op.genericOpen, op.genericClose, false,
                     false, false);
}

void Renderer::observeSkipped(std::size_t index) {
    const Element& element = elements_[index];
    if (element.kind == Element::Kind::Comment) {
        lastSourceEndLine_ = element.endLine;
        lastRenderedElement_ = index;
        return;
    }
    const TokenTag tag = element.tag;
    if (isOpenDelimiter(tag)) {
        Context ctx;
        ctx.openTag = tag;
        ctx.openIndex = index;
        const GroupInfo& info = groups_[index];
        ctx.matchIndex = info.match;
        ctx.kind = info.isOpen ? info.kind : GroupInfo::OpenKind::Block;
        stack_.push_back(ctx);
    } else if (isCloseDelimiter(tag)) {
        if (!stack_.empty()) {
            stack_.pop_back();
        }
    }
    if (tag == TokenTag::T_COMMA || tag == TokenTag::T_SEMI) {
        const Context* ctx = topContext();
        if (ctx == nullptr || ctx->openTag == TokenTag::T_LCURLY) {
            pending_ = PendingBreak::Newline;
        }
    }
    prevTokenIndex_ = index;
    prevTag_ = tag;
    hasPrevToken_ = true;
    prevUnaryPrefix_ = false;
    prevClosureOpen_ = false;
    prevClosureClose_ = false;
    prevGenericOpen_ = false;
    prevGenericClose_ = false;
    prevInlineBraceOpen_ = false;
    prevColonWasSlice_ = false;
    prevInlineComment_ = false;
    prevWasBlockClose_ = tag == TokenTag::T_RCURLY;
    lastSourceEndLine_ = element.endLine;
    lastTokenSourceEndLine_ = element.endLine;
    lastRenderedElement_ = index;
    outputHasContent_ = true;
}

void Renderer::renderSuppressed(ByteRange range, std::size_t& index) {
    const bool startsAtLineStart =
        range.start == static_cast<ByteOffset>(
                           lines_.lineStart(lines_.lineOf(range.start)));
    if (pending_ != PendingBreak::None) {
        flushPendingBreak(false);
    }
    if (startsAtLineStart) {
        if (!out_.atLineStart()) {
            out_.newline();
        }
        if (outputHasContent_ && index < elements_.size() &&
            elements_[index].blankLinesBefore > 0 &&
            out_.atLineStart()) {
            out_.blankLine();
        }
    } else if (!out_.atLineStart()) {
        if (!out_.empty() && out_.str().back() != ' ' &&
            out_.str().back() != '\t') {
            out_.space();
        }
    }
    const ByteOffset end = std::min<ByteOffset>(
        range.end, static_cast<ByteOffset>(source_.size()));
    if (end > range.start) {
        out_.writeRaw(
            source_.substr(range.start, static_cast<std::size_t>(end - range.start)));
    }
    pending_ = PendingBreak::None;
    pendingBlank_ = false;
    while (index + 1 < elements_.size() &&
           elements_[index].start < end) {
        observeSkipped(index);
        const bool done = elements_[index + 1].start >= end;
        ++index;
        if (done) {
            break;
        }
    }
    if (index < elements_.size() && elements_[index].start < end) {
        observeSkipped(index);
    }
    outputHasContent_ = true;
}

std::string Renderer::render() {
    precompute();
    std::size_t index = 0;
    while (index < elements_.size()) {
        while (rangeIndex_ < suppressions_.ranges.size() &&
               suppressions_.ranges[rangeIndex_].end <=
                   elements_[index].start) {
            ++rangeIndex_;
        }
        if (rangeIndex_ < suppressions_.ranges.size()) {
            const ByteRange& range = suppressions_.ranges[rangeIndex_];
            if (elements_[index].start >= range.start &&
                elements_[index].start < range.end) {
                renderSuppressed(range, index);
                ++rangeIndex_;
                continue;
            }
        }
        const Element& element = elements_[index];
        if (element.kind == Element::Kind::Comment) {
            renderComment(index);
        } else {
            renderToken(index);
        }
        lastRenderedElement_ = index;
        ++index;
    }
    if (pending_ != PendingBreak::None) {
        flushPendingBreak(false);
    }
    if (!out_.atLineStart()) {
        out_.newline();
    }
    std::string text = out_.take();
    // Normalize trailing blank lines while preserving a single final line
    // terminator for non-empty output.
    auto isSpaceOrNewline = [](char c) {
        return c == ' ' || c == '\t' || c == '\r' || c == '\n';
    };
    std::size_t end = text.size();
    while (end > 0 && isSpaceOrNewline(text[end - 1])) {
        --end;
    }
    if (end == 0) {
        return {};
    }
    text.resize(end);
    text += out_.lineEnding();
    return text;
}

}  // namespace cora::fmt

namespace cora::fmt {
namespace {

[[nodiscard]] FormatResult formatImpl(std::string_view source,
                                      const FormatOptions& options,
                                      diag::DiagnosticEngine* engine,
                                      core::FileID fileId) {
    FormatResult result;

    std::string validationError;
    if (!validateOptions(options, validationError)) {
        appendDiagnostic(result.diagnostics, diag::Severity::Error, 0,
                         static_cast<ByteOffset>(
                             std::min<std::size_t>(source.size(), 1)),
                         std::move(validationError));
        result.output.assign(source);
        result.changed = false;
        result.success = false;
        if (engine != nullptr) {
            reportToEngine(*engine, result.diagnostics.back().severity,
                           result.diagnostics.back().message, 0, 1, fileId);
        }
        return result;
    }

    const bool hasBom = source.size() >= 3 &&
                        static_cast<unsigned char>(source[0]) == 0xEF &&
                        static_cast<unsigned char>(source[1]) == 0xBB &&
                        static_cast<unsigned char>(source[2]) == 0xBF;
    const ByteOffset bomShift = hasBom ? 3 : 0;
    const std::string_view body = hasBom ? source.substr(3) : source;

    parser::Parser parser(body);
    const ast::AST& tree = parser.parse();

    bool failed = false;
    for (const ast::ParseError& error : tree.errors) {
        const ByteOffset start =
            static_cast<ByteOffset>(error.span.start_offset) + bomShift;
        const ByteOffset end =
            static_cast<ByteOffset>(error.span.end_offset) + bomShift;
        appendDiagnostic(result.diagnostics, error.severity, start, end,
                         error.message);
        if (engine != nullptr) {
            reportToEngine(*engine, error.severity, error.message, start, end,
                           fileId);
        }
        if (diag::is_error_severity(error.severity)) {
            failed = true;
        }
    }
    if (failed) {
        result.output.assign(source);
        result.changed = false;
        result.success = false;
        return result;
    }

    LineMap lines(body);
    std::vector<Element> elements = detail::collectElements(body, lines);
    detail::sortImports(body, lines, elements, tree);
    const detail::SuppressionResult suppressions =
        detail::analyzeSuppressions(body, lines, elements, tree, 0);

    for (const FormatDiagnostic& warning : suppressions.warnings) {
        result.diagnostics.push_back(warning);
        result.diagnostics.back().startOffset += bomShift;
        result.diagnostics.back().endOffset += bomShift;
        if (engine != nullptr) {
            reportToEngine(*engine, warning.severity, warning.message,
                           warning.startOffset + bomShift,
                           warning.endOffset + bomShift, fileId);
        }
    }

    if (suppressions.ignoreFile) {
        result.output.assign(source);
        result.changed = false;
        result.success = true;
        return result;
    }

    bool useCrlf = false;
    switch (options.lineEnding) {
        case FormatOptions::LineEnding::CRLF:
            useCrlf = true;
            break;
        case FormatOptions::LineEnding::LF:
            useCrlf = false;
            break;
        case FormatOptions::LineEnding::Auto:
            useCrlf = detectCrlf(body);
            break;
    }

    Renderer renderer(body, options, lines, elements, tree, suppressions,
                      useCrlf);
    std::string formatted = renderer.render();
    if (hasBom) {
        std::string withBom;
        withBom.reserve(formatted.size() + 3);
        withBom.append("\xEF\xBB\xBF");
        withBom.append(formatted);
        formatted = std::move(withBom);
    }

    result.changed = formatted != source;
    result.output = std::move(formatted);
    result.success = true;
    return result;
}

}  // namespace

FormatResult format(SourceView source, const FormatOptions& options) {
    return formatImpl(source, options, nullptr, core::INVALID_FILE_ID);
}

FormatResult format(SourceView source, const FormatOptions& options,
                    diag::DiagnosticEngine& diagnostics,
                    core::FileID file_id) {
    return formatImpl(source, options, &diagnostics, file_id);
}

}  // namespace cora::fmt
