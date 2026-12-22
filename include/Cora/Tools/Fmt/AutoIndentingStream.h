/**
 * @file AutoIndentingStream.h
 * @brief Output stream that manages indentation, line endings, and display
 *        columns for the formatter.
 */
#ifndef CORA_TOOLS_FMT_AUTOINDENTINGSTREAM_H
#define CORA_TOOLS_FMT_AUTOINDENTINGSTREAM_H

#include <Cora/Tools/Fmt/FormatOptions.h>

#include <cstddef>
#include <string>
#include <string_view>

namespace cora::fmt {

/**
 * @brief Returns the display width of `text` in terminal columns.
 *
 * UTF-8 is decoded without allocating; combining marks count as zero
 * columns, East Asian wide characters and emoji as two, and tabs advance to
 * the next multiple of `tabWidth`. Invalid bytes count as one column.
 */
[[nodiscard]] std::size_t displayWidth(std::string_view text,
                                       unsigned tabWidth = 4) noexcept;

/**
 * @brief Lazy-indenting output buffer used by the formatter.
 *
 * Indentation is emitted only when non-newline text is actually written on a
 * fresh line. Normal newlines use the configured line ending; `writeRaw`
 * preserves embedded bytes (used for comments and suppressed regions).
 */
class AutoIndentingStream final {
   public:
    /**
     * @param[in] options Style and line-ending configuration.
     * @param[in] useCRLF Resolved line-ending choice when options use `Auto`.
     */
    explicit AutoIndentingStream(const FormatOptions& options,
                                 bool useCRLF = false);

    /// @brief Writes normalized text, applying lazy indentation.
    void write(std::string_view text);
    /// @brief Writes bytes verbatim, updating line and column state.
    void writeRaw(std::string_view text);
    /// @brief Ensures one ASCII space separator when the line is non-empty.
    void space();
    /// @brief Trims trailing horizontal whitespace and ends the line.
    void newline();
    /// @brief Ensures exactly one empty line separates the next content.
    void blankLine();
    /// @brief Increases the indentation level by one.
    void indent();
    /// @brief Decreases the indentation level by one, clamping at zero.
    void dedent();
    /// @brief Sets the indentation level directly.
    void setIndentLevel(unsigned level);

    /// @brief Returns the current indentation level.
    [[nodiscard]] unsigned indentLevel() const noexcept { return indent_; }
    /// @brief Returns the current display column (zero-based).
    [[nodiscard]] unsigned currentColumn() const noexcept { return column_; }
    /// @brief Returns true when the next write starts a fresh line.
    [[nodiscard]] bool atLineStart() const noexcept { return lineStart_; }
    /// @brief Returns true when the output buffer is empty.
    [[nodiscard]] bool empty() const noexcept { return output_.empty(); }
    /// @brief Returns the bytes buffered so far.
    [[nodiscard]] const std::string& str() const noexcept { return output_; }
    /// @brief Moves out the buffered output.
    [[nodiscard]] std::string take() { return std::move(output_); }

    /// @brief Returns the configured line ending bytes.
    [[nodiscard]] std::string_view lineEnding() const noexcept {
        return useCRLF_ ? std::string_view("\r\n") : std::string_view("\n");
    }

   private:
    void trimLineTrailingSpaces();
    void emitIndent();

    FormatOptions options_;
    bool useCRLF_ = false;
    std::string output_;
    unsigned indent_ = 0;
    unsigned column_ = 0;
    std::size_t lineStartPos_ = 0;
    bool lineStart_ = true;
    bool pendingIndent_ = true;
};

}  // namespace cora::fmt

#endif  // CORA_TOOLS_FMT_AUTOINDENTINGSTREAM_H
