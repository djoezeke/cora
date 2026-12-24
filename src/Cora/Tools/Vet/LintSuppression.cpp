/**
 * @file LintSuppression.cpp
 * @brief Implements lazy comment scanning and `cora-vet` suppression matching.
 */
#include <Cora/Tools/Vet/LintSuppression.h>

#include <algorithm>
#include <cctype>

namespace cora::vet {
namespace {

[[nodiscard]] bool isSpace(char ch) noexcept {
    return ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n' || ch == '\f' ||
           ch == '\v';
}

[[nodiscard]] std::string_view trimView(std::string_view text) noexcept {
    while (!text.empty() && isSpace(text.front())) {
        text.remove_prefix(1);
    }
    while (!text.empty() && isSpace(text.back())) {
        text.remove_suffix(1);
    }
    return text;
}

[[nodiscard]] bool startsWithNoCase(std::string_view text,
                                    std::string_view prefix) noexcept {
    if (text.size() < prefix.size()) {
        return false;
    }
    for (std::size_t index = 0; index < prefix.size(); ++index) {
        const unsigned char left = static_cast<unsigned char>(text[index]);
        const unsigned char right = static_cast<unsigned char>(prefix[index]);
        if (std::tolower(left) != std::tolower(right)) {
            return false;
        }
    }
    return true;
}

[[nodiscard]] std::vector<std::string> parseRuleList(std::string_view raw) {
    std::vector<std::string> result;
    const std::size_t left = raw.find('[');
    const std::size_t right = raw.rfind(']');
    if (left == std::string_view::npos || right == std::string_view::npos ||
        right < left) {
        return result;
    }
    const std::string_view inner = raw.substr(left + 1, right - left - 1);
    std::size_t start = 0;
    while (start <= inner.size()) {
        const std::size_t comma = inner.find(',', start);
        const std::string_view piece = trimView(inner.substr(
            start, comma == std::string_view::npos ? std::string_view::npos
                                                   : comma - start));
        if (!piece.empty()) {
            const std::string normalized = normalizeRuleId(piece);
            if (!normalized.empty()) {
                result.push_back(normalized);
            }
        }
        if (comma == std::string_view::npos) {
            break;
        }
        start = comma + 1;
    }
    return result;
}

class SuppressionParser {
   public:
    explicit SuppressionParser(std::string_view source) : source_(source) {}

    void parse() {
        buildLineStarts();
        std::size_t index = 0;
        while (index < source_.size()) {
            const char ch = source_[index];
            if (ch == '"') {
                skipQuoted(index, '"');
            } else if (ch == '\'') {
                skipQuoted(index, '\'');
            } else if (ch == '/' && index + 1 < source_.size() &&
                       source_[index + 1] == '/') {
                const std::size_t comment_start = index;
                index += 2;
                const std::size_t body_start = index;
                while (index < source_.size() && source_[index] != '\n' &&
                       source_[index] != '\r') {
                    ++index;
                }
                const std::string_view body =
                    source_.substr(body_start, index - body_start);
                considerDirective(body, comment_start, index);
            } else if (ch == '/' && index + 1 < source_.size() &&
                       source_[index + 1] == '*') {
                const std::size_t comment_start = index;
                index += 2;
                const std::size_t body_start = index;
                while (index + 1 < source_.size() &&
                       !(source_[index] == '*' && source_[index + 1] == '/')) {
                    ++index;
                }
                const std::size_t body_end = index;
                if (index + 1 < source_.size()) {
                    index += 2;
                } else {
                    index = source_.size();
                }
                considerDirective(
                    source_.substr(body_start, body_end - body_start),
                    comment_start, index);
            } else {
                ++index;
            }
        }
    }

   public:
    [[nodiscard]] std::vector<SuppressionDirective> takeDirectives() {
        return std::move(directives_);
    }
    [[nodiscard]] std::vector<std::uint32_t> takeLineStarts() {
        return std::move(line_starts_);
    }

   private:
    void buildLineStarts() {
        line_starts_.clear();
        line_starts_.push_back(0);
        for (std::size_t index = 0; index < source_.size(); ++index) {
            if (source_[index] == '\n' && index + 1 < source_.size()) {
                line_starts_.push_back(static_cast<std::uint32_t>(index + 1));
            }
        }
    }

    void skipQuoted(std::size_t& index, char quote) {
        ++index;
        bool escaped = false;
        while (index < source_.size()) {
            const char ch = source_[index];
            if (escaped) {
                escaped = false;
                ++index;
                continue;
            }
            if (ch == '\\') {
                escaped = true;
                ++index;
                continue;
            }
            ++index;
            if (ch == quote) {
                break;
            }
            if (ch == '\n' && quote == '\'') {
                break;
            }
        }
    }

    [[nodiscard]] std::uint32_t lineForOffset(std::uint32_t offset) const {
        const auto it =
            std::upper_bound(line_starts_.begin(), line_starts_.end(), offset);
        const std::size_t distance =
            static_cast<std::size_t>(it - line_starts_.begin());
        return static_cast<std::uint32_t>(distance == 0 ? 1 : distance);
    }

    [[nodiscard]] bool isStandalone(std::uint32_t comment_start,
                                    std::uint32_t line) const {
        if (line == 0 || line > line_starts_.size()) {
            return false;
        }
        const std::uint32_t line_start = line_starts_[line - 1];
        for (std::uint32_t index = line_start; index < comment_start; ++index) {
            if (source_[index] != ' ' && source_[index] != '\t') {
                return false;
            }
        }
        return true;
    }

    void considerDirective(std::string_view body, std::size_t comment_start,
                           std::size_t comment_end) {
        // Strip a leading `*` from block comment continuation lines.
        std::string_view trimmed = trimView(body);
        while (!trimmed.empty() && trimmed.front() == '*') {
            trimmed.remove_prefix(1);
            trimmed = trimView(trimmed);
        }
        constexpr std::string_view marker = "cora-vet:";
        if (!startsWithNoCase(trimmed, marker)) {
            return;
        }
        trimmed.remove_prefix(marker.size());
        trimmed = trimView(trimmed);
        std::size_t word_end = 0;
        while (word_end < trimmed.size()) {
            const char ch = trimmed[word_end];
            if (isSpace(ch) || ch == '[' || ch == '(' || ch == ':') {
                break;
            }
            ++word_end;
        }
        std::string keyword;
        keyword.reserve(word_end);
        for (std::size_t index = 0; index < word_end; ++index) {
            keyword.push_back(static_cast<char>(
                std::tolower(static_cast<unsigned char>(trimmed[index]))));
        }
        if (keyword != "ignore" && keyword != "ignore-file") {
            return;
        }
        SuppressionDirective directive;
        directive.start_offset = static_cast<std::uint32_t>(comment_start);
        directive.end_offset = static_cast<std::uint32_t>(comment_end);
        directive.line =
            lineForOffset(static_cast<std::uint32_t>(comment_start));
        directive.standalone = isStandalone(
            static_cast<std::uint32_t>(comment_start), directive.line);
        directive.file_wide = keyword == "ignore-file";
        directive.rules = parseRuleList(trimmed);
        directives_.push_back(std::move(directive));
    }

    std::string_view source_;
    std::vector<SuppressionDirective> directives_;
    std::vector<std::uint32_t> line_starts_;
};

}  // namespace

bool SuppressionDirective::matches(std::string_view rule_id) const {
    if (rules.empty()) {
        return true;
    }
    const std::string normalized = normalizeRuleId(rule_id);
    for (const std::string& rule : rules) {
        if (rule == normalized || normalizeRuleId(rule) == normalized) {
            return true;
        }
    }
    return false;
}

LintSuppression LintSuppression::parse(std::string_view source) {
    LintSuppression result;
    SuppressionParser parser(source);
    parser.parse();
    result.directives_ = parser.takeDirectives();
    result.line_starts_ = parser.takeLineStarts();
    return result;
}

bool LintSuppression::is_suppressed(std::string_view rule_id,
                                    std::uint32_t offset, std::uint32_t line,
                                    bool mark_used) const {
    if (directives_.empty()) {
        return false;
    }
    const std::uint32_t effective_line = line != 0 ? line : line_at(offset);
    bool suppressed = false;
    for (const SuppressionDirective& directive : directives_) {
        if (!directive.matches(rule_id)) {
            continue;
        }
        bool applies = false;
        if (directive.file_wide) {
            applies = true;
        } else if (directive.standalone) {
            applies = effective_line == directive.line ||
                      effective_line == directive.line + 1;
        } else {
            applies = effective_line == directive.line;
        }
        if (!applies) {
            continue;
        }
        suppressed = true;
        if (mark_used) {
            directive.used = true;
        }
    }
    return suppressed;
}

std::vector<const SuppressionDirective*> LintSuppression::unused() const {
    std::vector<const SuppressionDirective*> result;
    for (const SuppressionDirective& directive : directives_) {
        if (!directive.used) {
            result.push_back(&directive);
        }
    }
    return result;
}

std::uint32_t LintSuppression::line_at(std::uint32_t offset) const noexcept {
    if (line_starts_.empty()) {
        std::uint32_t line = 1;
        return line;
    }
    const auto it =
        std::upper_bound(line_starts_.begin(), line_starts_.end(), offset);
    const std::size_t distance =
        static_cast<std::size_t>(it - line_starts_.begin());
    return static_cast<std::uint32_t>(distance == 0 ? 1 : distance);
}

}  // namespace cora::vet
