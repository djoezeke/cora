/**
 * @file Internal.h
 * @brief Internal formatter data structures shared across CoraFmt sources.
 */
#ifndef CORA_FMT_INTERNAL_H
#define CORA_FMT_INTERNAL_H

#include <Cora/AST/AST.h>
#include <Cora/Lexer/Token.h>
#include <Cora/Tools/Fmt/FormatResult.h>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace cora::fmt::detail {

using TokenTag = cora::Token::Tag;
using ByteOffset = std::uint32_t;

/** @brief Kind of comment captured from lexer trivia gaps. */
enum class CommentKind : std::uint8_t {
    Line,     ///< `// ...`
    Block,    ///< `/* ... */`
    DocLine,  ///< `//! ...` (retained by the lexer as a token)
    DocBlock, ///< `/*! ... */`
};

/** @brief Formatter suppression directive parsed from a comment body. */
enum class DirectiveKind : std::uint8_t {
    None,
    Off,
    On,
    Skip,
    IgnoreFile,
};

/** @brief One token or comment in source order. */
struct Element {
    enum class Kind : std::uint8_t { Token, Comment };

    Kind kind = Kind::Token;
    TokenTag tag = TokenTag::T_EOF;
    CommentKind commentKind = CommentKind::Line;
    DirectiveKind directive = DirectiveKind::None;

    ByteOffset start = 0;
    ByteOffset end = 0;
    std::uint32_t startLine = 0;
    std::uint32_t endLine = 0;

    // Trivia/original layout facts used for comment and blank-line handling.
    bool lineStartOnly = true;
    bool isTrailingComment = false;
    int blankLinesBefore = 0;
    bool forceBlankLineBefore = false;

    std::string_view text;
};

/** @brief Maps byte offsets to zero-based lines and line boundaries. */
class LineMap final {
   public:
    explicit LineMap(std::string_view source);

    /** @brief Returns the zero-based line containing `offset`. */
    [[nodiscard]] std::uint32_t lineOf(std::size_t offset) const noexcept;
    /** @brief Returns the byte offset where `line` begins. */
    [[nodiscard]] std::size_t lineStart(std::uint32_t line) const noexcept;
    /** @brief Returns one past the content end of `line` (before CR/LF). */
    [[nodiscard]] std::size_t lineContentEnd(std::uint32_t line) const noexcept;
    /** @brief Returns one past the line terminator, or EOF. */
    [[nodiscard]] std::size_t lineEnd(std::uint32_t line) const noexcept;
    /** @brief Returns the number of lines. */
    [[nodiscard]] std::uint32_t lineCount() const noexcept {
        return static_cast<std::uint32_t>(starts_.size());
    }

   private:
    std::string_view source_;
    std::vector<std::uint32_t> starts_;
};

/** @brief Half-open source byte range. */
struct ByteRange {
    ByteOffset start = 0;
    ByteOffset end = 0;
};

/** @brief Result of directive/suppression analysis. */
struct SuppressionResult {
    bool ignoreFile = false;
    std::vector<ByteRange> ranges;
    std::vector<FormatDiagnostic> warnings;
};

/** @brief Collects tokens and all comments in source order. */
[[nodiscard]] std::vector<Element> collectElements(std::string_view source,
                                                   const LineMap& lines);

/** @brief Parses a `cora-fmt: ...` directive from a comment element. */
[[nodiscard]] DirectiveKind parseDirective(std::string_view commentText,
                                           CommentKind kind) noexcept;

/** @brief Analyzes directives, off/on regions, and skip node ranges. */
[[nodiscard]] SuppressionResult analyzeSuppressions(
    std::string_view source, const LineMap& lines,
    std::vector<Element>& elements, const ast::AST& tree,
    std::size_t leadingTokenIndex);

/**
 * @brief Sorts safe contiguous top-level import groups in-place.
 *
 * AST top-level ImportDecl ranges determine which statements are eligible.
 */
void sortImports(std::string_view source, const LineMap& lines,
                 std::vector<Element>& elements, const ast::AST& tree);

/** @brief Returns true when `tag` is a keyword token tag. */
[[nodiscard]] bool isKeyword(TokenTag tag) noexcept;

}  // namespace cora::fmt::detail

#endif  // CORA_FMT_INTERNAL_H
