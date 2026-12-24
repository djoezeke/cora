/**
 * @file AnalysisConfig.cpp
 * @brief Implements rule selection, overrides, exclusions, and `[vet]` TOML
 *        configuration merging.
 */
#include <Cora/Tools/Vet/AnalysisConfig.h>

#include <algorithm>
#include <cctype>
#include <fstream>
#include <iterator>
#include <sstream>

namespace cora::vet {
namespace {

[[nodiscard]] std::string trimText(std::string_view text) {
    while (!text.empty() &&
           (text.front() == ' ' || text.front() == '\t' ||
            text.front() == '\r' || text.front() == '\n')) {
        text.remove_prefix(1);
    }
    while (!text.empty() &&
           (text.back() == ' ' || text.back() == '\t' ||
            text.back() == '\r' || text.back() == '\n')) {
        text.remove_suffix(1);
    }
    return std::string(text);
}

[[nodiscard]] std::string lowerText(std::string_view text) {
    std::string result;
    result.reserve(text.size());
    for (const char ch : text) {
        result.push_back(static_cast<char>(
            std::tolower(static_cast<unsigned char>(ch))));
    }
    return result;
}

[[nodiscard]] std::string stripComment(std::string_view line) {
    bool in_string = false;
    bool escaped = false;
    for (std::size_t i = 0; i < line.size(); ++i) {
        const char ch = line[i];
        if (in_string) {
            if (escaped) {
                escaped = false;
            } else if (ch == '\\') {
                escaped = true;
            } else if (ch == '"') {
                in_string = false;
            }
            continue;
        }
        if (ch == '"') {
            in_string = true;
        } else if (ch == '#') {
            return std::string(line.substr(0, i));
        }
    }
    return std::string(line);
}

[[nodiscard]] std::vector<std::string> parseStringList(std::string_view raw) {
    std::vector<std::string> result;
    std::string text(raw);
    const std::size_t left = text.find('[');
    const std::size_t right = text.rfind(']');
    if (left != std::string::npos && right != std::string::npos &&
        right > left) {
        text = text.substr(left + 1, right - left - 1);
    }
    std::string current;
    bool in_string = false;
    bool escaped = false;
    for (const char ch : text) {
        if (in_string) {
            if (escaped) {
                current.push_back(ch);
                escaped = false;
            } else if (ch == '\\') {
                escaped = true;
            } else if (ch == '"') {
                in_string = false;
                result.push_back(trimText(current));
                current.clear();
            } else {
                current.push_back(ch);
            }
            continue;
        }
        if (ch == '"') {
            in_string = true;
        } else if (ch == ',') {
            const std::string item = trimText(current);
            if (!item.empty()) {
                // Bare list entries are accepted for convenience.
                std::string cleaned = item;
                if (!cleaned.empty() && cleaned.front() == '"') {
                    cleaned.erase(cleaned.begin());
                }
                if (!cleaned.empty() && cleaned.back() == '"') {
                    cleaned.pop_back();
                }
                result.push_back(trimText(cleaned));
            }
            current.clear();
        } else {
            current.push_back(ch);
        }
    }
    const std::string tail = trimText(current);
    if (!tail.empty()) {
        result.push_back(tail);
    }
    return result;
}

[[nodiscard]] bool globMatch(std::string_view pattern,
                             std::string_view text) {
    const auto match = [&](auto&& self, std::size_t pi,
                           std::size_t ti) -> bool {
        while (pi < pattern.size()) {
            const char pc = pattern[pi];
            if (pc == '*') {
                const bool doubleStar =
                    pi + 1 < pattern.size() && pattern[pi + 1] == '*';
                std::size_t nextPi = pi + (doubleStar ? 2 : 1);
                if (doubleStar) {
                    while (nextPi < pattern.size() && pattern[nextPi] == '*') {
                        ++nextPi;
                    }
                    if (nextPi < pattern.size() && pattern[nextPi] == '/') {
                        if (self(self, nextPi + 1, ti)) {
                            return true;
                        }
                    }
                }
                for (std::size_t end = ti; end <= text.size(); ++end) {
                    if (!doubleStar && end > ti && text[end - 1] == '/') {
                        break;
                    }
                    if (self(self, nextPi, end)) {
                        return true;
                    }
                    if (end == text.size()) {
                        break;
                    }
                }
                return false;
            }
            if (ti >= text.size()) {
                return false;
            }
            if (pc == '?') {
                if (text[ti] == '/') {
                    return false;
                }
                ++pi;
                ++ti;
                continue;
            }
            if (pc == '[') {
                std::size_t close = pi + 1;
                bool negate = false;
                if (close < pattern.size() &&
                    (pattern[close] == '!' || pattern[close] == '^')) {
                    negate = true;
                    ++close;
                }
                bool matched = false;
                bool closed = false;
                while (close < pattern.size()) {
                    if (pattern[close] == ']') {
                        closed = true;
                        break;
                    }
                    const char first = pattern[close];
                    if (close + 2 < pattern.size() &&
                        pattern[close + 1] == '-' &&
                        pattern[close + 2] != ']') {
                        const char last = pattern[close + 2];
                        if (text[ti] >= first && text[ti] <= last) {
                            matched = true;
                        }
                        close += 3;
                    } else {
                        if (text[ti] == first) {
                            matched = true;
                        }
                        ++close;
                    }
                }
                if (!closed) {
                    if (text[ti] != '[') {
                        return false;
                    }
                    ++pi;
                    ++ti;
                    continue;
                }
                if (negate) {
                    matched = !matched;
                }
                if (!matched || text[ti] == '/') {
                    return false;
                }
                pi = close + 1;
                ++ti;
                continue;
            }
            if (pc == '\\' && pi + 1 < pattern.size()) {
                ++pi;
                if (pattern[pi] != text[ti]) {
                    return false;
                }
                ++pi;
                ++ti;
                continue;
            }
            if (pc != text[ti]) {
                return false;
            }
            ++pi;
            ++ti;
        }
        return ti == text.size();
    };
    return match(match, 0, 0);
}

[[nodiscard]] std::string normalizeSlashPath(std::string_view raw) {
    std::string text(raw);
    std::replace(text.begin(), text.end(), '\\', '/');
    while (text.size() > 2 && text[0] == '.' && text[1] == '/') {
        text.erase(0, 2);
    }
    return text;
}

[[nodiscard]] std::string normalizePattern(std::string_view raw) {
    std::string pattern = trimText(raw);
    std::replace(pattern.begin(), pattern.end(), '\\', '/');
    while (pattern.size() > 2 && pattern[0] == '.' && pattern[1] == '/') {
        pattern.erase(0, 2);
    }
    return pattern;
}

[[nodiscard]] bool pathMatches(std::string_view path,
                               std::string_view pattern) {
    if (pattern.empty()) {
        return false;
    }
    const std::string normalized = normalizeSlashPath(path);
    if (normalized.empty()) {
        return false;
    }
    auto addUnique = [](std::vector<std::string>& variants,
                        const std::string& value) {
        if (!value.empty() &&
            std::find(variants.begin(), variants.end(), value) ==
                variants.end()) {
            variants.push_back(value);
        }
    };
    std::vector<std::string> variants;
    addUnique(variants, normalized);
    const std::filesystem::path candidate = std::filesystem::path(normalized);
    const std::filesystem::path lexical = candidate.lexically_normal();
    addUnique(variants, normalizeSlashPath(lexical.generic_string()));
    std::error_code ec;
    const std::filesystem::path cwd = std::filesystem::current_path(ec);
    if (!ec) {
        const std::filesystem::path relative = lexical.lexically_relative(cwd);
        const std::string relText =
            normalizeSlashPath(relative.generic_string());
        if (!relText.empty() && relText.rfind("..", 0) != 0) {
            addUnique(variants, relText);
        }
    }
    const std::filesystem::path absolute =
        std::filesystem::absolute(lexical, ec);
    if (!ec) {
        addUnique(variants, normalizeSlashPath(absolute.generic_string()));
    }
    if (pattern.find('/') == std::string::npos) {
        addUnique(variants, lexical.filename().generic_string());
    }

    std::string prefixLess;
    if (pattern.size() > 3 &&
        pattern.compare(pattern.size() - 3, 3, "/**") == 0) {
        prefixLess = std::string(pattern.substr(0, pattern.size() - 3));
    }
    const bool literalPattern =
        pattern.find_first_of("*?[") == std::string_view::npos;
    const std::string_view prefix =
        literalPattern ? pattern : std::string_view(prefixLess);
    for (const std::string& variant : variants) {
        if (globMatch(pattern, variant)) {
            return true;
        }
        if (!prefix.empty() &&
            (variant == prefix ||
             (variant.size() > prefix.size() &&
              variant.compare(0, prefix.size(), prefix) == 0 &&
              variant[prefix.size()] == '/'))) {
            return true;
        }
    }
    return false;
}
}  // namespace

const char* fixModeName(FixMode mode) noexcept {
    switch (mode) {
        case FixMode::None:
            return "none";
        case FixMode::Safe:
            return "safe";
        case FixMode::Unsafe:
            return "unsafe";
    }
    return "none";
}

bool AnalysisConfig::rule_enabled(std::string_view rule_id) const {
    const std::string key = normalizeRuleId(rule_id);
    if (const auto found = enabled_.find(key); found != enabled_.end()) {
        return found->second;
    }
    if (const auto found = severity_.find(key); found != severity_.end()) {
        return found->second != Severity::Allow;
    }
    return true;
}

void AnalysisConfig::set_rule_enabled(std::string_view rule_id, bool enabled) {
    const std::string key = normalizeRuleId(rule_id);
    if (key.empty()) {
        return;
    }
    enabled_[key] = enabled;
    if (enabled && severity_.contains(key) &&
        severity_[key] == Severity::Allow) {
        severity_.erase(key);
    }
}

Severity AnalysisConfig::severity_for(std::string_view rule_id,
                                      Severity default_severity) const {
    const std::string key = normalizeRuleId(rule_id);
    if (const auto found = enabled_.find(key);
        found != enabled_.end() && !found->second) {
        return Severity::Allow;
    }
    if (const auto found = severity_.find(key); found != severity_.end()) {
        return found->second == Severity::Allow ? Severity::Allow
                                                : found->second;
    }
    return default_severity;
}

void AnalysisConfig::set_severity(std::string_view rule_id, Severity severity) {
    const std::string key = normalizeRuleId(rule_id);
    if (key.empty()) {
        return;
    }
    severity_[key] = severity;
    if (severity == Severity::Allow) {
        enabled_[key] = false;
    } else if (const auto found = enabled_.find(key);
               found != enabled_.end() && !found->second) {
        enabled_.erase(found);
    }
}

bool AnalysisConfig::has_severity_override(std::string_view rule_id) const {
    return severity_.contains(normalizeRuleId(rule_id));
}

bool AnalysisConfig::is_excluded(std::string_view path) const {
    const std::string normalized = normalizeSlashPath(path);
    for (const std::string& pattern : excludes_) {
        if (pathMatches(normalized, pattern)) {
            return true;
        }
    }
    return false;
}

void AnalysisConfig::add_exclusion(std::string_view pattern) {
    std::string normalized = normalizePattern(pattern);
    if (normalized.empty()) {
        return;
    }
    if (std::find(excludes_.begin(), excludes_.end(), normalized) ==
        excludes_.end()) {
        excludes_.push_back(std::move(normalized));
    }
}

void AnalysisConfig::enable_category(RuleCategory category, bool enabled) {
    category_enabled_[static_cast<unsigned>(category)] = enabled;
}

std::optional<bool> AnalysisConfig::category_override(
    RuleCategory category) const {
    const auto found = category_enabled_.find(static_cast<unsigned>(category));
    if (found == category_enabled_.end()) {
        return std::nullopt;
    }
    return found->second;
}

std::vector<std::string> AnalysisConfig::configured_rules() const {
    std::vector<std::string> result;
    result.reserve(enabled_.size() + severity_.size());
    for (const auto& [name, value] : enabled_) {
        (void)value;
        result.push_back(name);
    }
    for (const auto& [name, value] : severity_) {
        (void)value;
        if (!enabled_.contains(name)) {
            result.push_back(name);
        }
    }
    std::sort(result.begin(), result.end());
    result.erase(std::unique(result.begin(), result.end()), result.end());
    return result;
}

bool AnalysisConfig::merge_toml(std::string_view text, std::string* error) {
    bool in_vet = false;
    std::istringstream stream{std::string(text)};
    std::string raw_line;
    std::size_t line_number = 0;
    while (std::getline(stream, raw_line)) {
        ++line_number;
        const std::string without_comment = stripComment(raw_line);
        const std::string line = trimText(without_comment);
        if (line.empty()) {
            continue;
        }
        if (line.front() == '[') {
            const std::size_t close = line.find(']');
            if (close == std::string::npos) {
                if (error != nullptr) {
                    *error = "line " + std::to_string(line_number) +
                             ": unclosed table header";
                }
                return false;
            }
            const std::string table =
                lowerText(trimText(line.substr(1, close - 1)));
            in_vet = table == "vet" || table.rfind("vet.", 0) == 0;
            continue;
        }
        if (!in_vet) {
            continue;
        }
        const std::size_t equals = line.find('=');
        if (equals == std::string::npos) {
            if (error != nullptr) {
                *error = "line " + std::to_string(line_number) +
                         ": expected key = value";
            }
            return false;
        }
        const std::string key =
            lowerText(trimText(line.substr(0, equals)));
        const std::string value = trimText(line.substr(equals + 1));

        if (key == "fixed" || key == "fix") {
            const std::string mode = lowerText(parseStringList(value).empty()
                                                   ? value
                                                   : parseStringList(value).front());
            if (mode == "safe") {
                fix_mode_ = FixMode::Safe;
            } else if (mode == "unsafe") {
                fix_mode_ = FixMode::Unsafe;
            } else if (mode == "none" || mode == "false") {
                fix_mode_ = FixMode::None;
            }
        } else if (key == "unused_suppressions" ||
                   key == "unused-suppressions" || key == "warn_unused_ignores") {
            const std::string lowered = lowerText(value);
            report_unused_suppressions_ =
                lowered == "true" || lowered == "1" || lowered == "yes";
        } else if (key == "exclude" || key == "excludes") {
            for (const std::string& item : parseStringList(value)) {
                add_exclusion(item);
            }
        } else if (key == "disabled" || key == "disable") {
            for (const std::string& item : parseStringList(value)) {
                disable_rule(item);
            }
        } else if (key == "enabled" || key == "rules") {
            for (const std::string& item : parseStringList(value)) {
                const std::string mode = lowerText(item);
                if (mode == "all" || mode == "warnings") {
                    continue;
                }
                if (const auto severity = parseSeverity(mode); severity) {
                    set_severity(item, *severity);
                } else {
                    enable_rule(item);
                }
            }
        } else if (key == "severity" || key == "severities") {
            // Support both `severity = { rule = "warn" }` and
            // `severity.rule = "warn"`.
            std::string entries = value;
            const std::size_t left = entries.find('{');
            const std::size_t right = entries.rfind('}');
            if (left != std::string::npos && right != std::string::npos &&
                right > left) {
                entries = entries.substr(left + 1, right - left - 1);
            }
            std::size_t start = 0;
            while (start < entries.size()) {
                const std::size_t comma = entries.find(',', start);
                const std::string part = trimText(
                    entries.substr(start, comma == std::string::npos
                                             ? std::string::npos
                                             : comma - start));
                if (!part.empty()) {
                    const std::size_t eq = part.find('=');
                    if (eq != std::string::npos) {
                        const std::string rule =
                            trimText(part.substr(0, eq));
                        std::string level =
                            lowerText(trimText(part.substr(eq + 1)));
                        if (level.size() >= 2 && level.front() == '"' &&
                            level.back() == '"') {
                            level = level.substr(1, level.size() - 2);
                        }
                        if (const auto severity = parseSeverity(level);
                            severity) {
                            set_severity(rule, *severity);
                        }
                    }
                }
                if (comma == std::string::npos) {
                    break;
                }
                start = comma + 1;
            }
        } else if (key.rfind("severity.", 0) == 0) {
            const std::string rule = trimText(key.substr(9));
            std::string level = lowerText(value);
            if (level.size() >= 2 && level.front() == '"' &&
                level.back() == '"') {
                level = level.substr(1, level.size() - 2);
            }
            if (const auto severity = parseSeverity(level); severity) {
                set_severity(rule, *severity);
            }
        }
    }
    return true;
}

bool AnalysisConfig::load_toml_file(const std::filesystem::path& path,
                                    std::string* error) {
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        if (error != nullptr) {
            *error = "cannot open configuration file: " + path.generic_string();
        }
        return false;
    }
    std::string text{std::istreambuf_iterator<char>(input),
                     std::istreambuf_iterator<char>()};
    return merge_toml(text, error);
}

}  // namespace cora::vet
