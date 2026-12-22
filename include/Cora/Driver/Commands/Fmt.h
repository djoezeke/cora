#ifndef CORA_DRIVER_COMMANDS_FMT_H
#define CORA_DRIVER_COMMANDS_FMT_H

#include <Cora/Core/ThreadPool.h>
#include <Cora/Driver/Argparse.h>
#include <Cora/Driver/Driver.h>
#include <Cora/Tools/Fmt/FormatResult.h>
#include <Cora/Tools/Fmt/FormatStyle.h>
#include <Cora/Tools/Fmt/Formatter.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <mutex>
#include <ostream>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <unordered_set>
#include <utility>
#include <vector>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <fcntl.h>
#include <io.h>
#include <windows.h>
#endif

namespace cora::driver {

namespace fmt_detail {

namespace fs = std::filesystem;

/// @brief Removes leading and trailing ASCII whitespace.
[[nodiscard]] inline std::string_view trim(std::string_view text) {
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
    return text;
}

/// @brief Normalizes a filesystem path for display and comparisons.
[[nodiscard]] inline std::string displayPath(const fs::path& path) {
    std::string text = path.lexically_normal().generic_string();
    while (text.size() > 2 && text[0] == '.' && text[1] == '/') {
        text.erase(0, 2);
    }
    if (text.empty()) {
        text = ".";
    }
    return text;
}

/// @brief Returns a stable identity key for de-duplicating discovered files.
[[nodiscard]] inline std::string canonicalKey(const fs::path& path) {
    std::error_code ec;
    fs::path canonical = fs::weakly_canonical(path, ec);
    if (ec || canonical.empty()) {
        canonical = fs::absolute(path, ec);
        if (ec || canonical.empty()) {
            canonical = path;
        }
    }
    std::string key = canonical.lexically_normal().generic_string();
#if defined(_WIN32)
    for (char& ch : key) {
        ch = static_cast<char>(
            std::tolower(static_cast<unsigned char>(ch)));
    }
#endif
    return key;
}

/// @brief Matches a slash-separated glob pattern against a path.
///
/// Supports `*` (any characters except `/`), `**` (any characters including
/// `/`, with `**/` also matching zero directories), `?` (one non-`/`
/// character), and `[abc]`/`[a-z]`/`[!abc]` character classes.
[[nodiscard]] inline bool globMatch(std::string_view pattern,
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
                    // Treat `**/` as also matching zero path segments.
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
                    char first = pattern[close];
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

/// @brief Normalizes a path into slash-separated form for glob matching.
[[nodiscard]] inline std::string slashPath(const fs::path& path) {
    std::string text = path.lexically_normal().generic_string();
    while (text.size() > 2 && text[0] == '.' && text[1] == '/') {
        text.erase(0, 2);
    }
    return text;
}

/// @brief Tests one exclusion pattern against a candidate path.
[[nodiscard]] inline bool matchesExclude(std::string_view raw_pattern,
                                         const fs::path& candidate) {
    std::string pattern(raw_pattern);
    std::replace(pattern.begin(), pattern.end(), '\\', '/');
    while (pattern.size() > 2 && pattern[0] == '.' && pattern[1] == '/') {
        pattern.erase(0, 2);
    }
    if (pattern.empty()) {
        return false;
    }
    std::vector<std::string> variants;
    const fs::path normalized = candidate.lexically_normal();
    const std::string display = displayPath(normalized);
    variants.push_back(display);
    variants.push_back(slashPath(normalized));
    std::error_code ec;
    const fs::path cwd = fs::current_path(ec);
    if (!ec) {
        const fs::path relative = normalized.lexically_relative(cwd);
        const std::string relText = slashPath(relative);
        if (!relText.empty() && relText.rfind("..", 0) != 0) {
            variants.push_back(relText);
        }
    }
    const fs::path absolute = fs::absolute(normalized, ec);
    if (!ec) {
        variants.push_back(slashPath(absolute));
    }
    const std::string filename = normalized.filename().generic_string();
    if (pattern.find('/') == std::string::npos) {
        variants.push_back(filename);
    }
    // A pattern ending in `/**` also excludes the directory itself.
    std::string prefixLess;
    if (pattern.size() > 3 &&
        pattern.compare(pattern.size() - 3, 3, "/**") == 0) {
        prefixLess = pattern.substr(0, pattern.size() - 3);
    }
    for (const std::string& variant : variants) {
        if (globMatch(pattern, variant)) {
            return true;
        }
        if (!prefixLess.empty() &&
            (variant == prefixLess ||
             (variant.size() > prefixLess.size() &&
              variant.compare(0, prefixLess.size(), prefixLess) == 0 &&
              variant[prefixLess.size()] == '/'))) {
            return true;
        }
    }
    return false;
}

/// @brief Returns true when `candidate` matches one of the exclusions.
[[nodiscard]] inline bool isExcluded(const fs::path& candidate,
                                     const std::vector<std::string>& excludes) {
    for (const std::string& pattern : excludes) {
        if (matchesExclude(pattern, candidate)) {
            return true;
        }
    }
    return false;
}

/// @brief Strips a trailing `/...` package pattern.
[[nodiscard]] inline fs::path stripEllipsis(const std::string& raw) {
    if (raw == "...") {
        return fs::path(".");
    }
    constexpr std::string_view suffix = "/...";
    if (raw.size() > suffix.size() &&
        raw.compare(raw.size() - suffix.size(), suffix.size(), suffix) == 0) {
        return fs::path(raw.substr(0, raw.size() - suffix.size()));
    }
    return fs::path(raw);
}

/// @brief Adds recursive `.cora` files from `dir` to `files`.
inline void collectDirectory(const fs::path& dir,
                             const std::vector<std::string>& excludes,
                             std::vector<fs::path>& files,
                             std::vector<std::string>& errors) {
    std::error_code ec;
    if (fs::is_symlink(dir, ec) && !ec) {
        return;
    }
    fs::recursive_directory_iterator it(
        dir, fs::directory_options::skip_permission_denied, ec);
    if (ec) {
        errors.push_back("cannot read directory '" + displayPath(dir) +
                         "': " + ec.message());
        return;
    }
    const fs::recursive_directory_iterator end;
    while (it != end) {
        const fs::directory_entry& entry = *it;
        const fs::path path = entry.path();
        std::error_code entryEc;
        const bool isSymlink = entry.is_symlink(entryEc);
        if (!entryEc && isSymlink &&
            entry.is_directory(entryEc) && !entryEc) {
            it.disable_recursion_pending();
        } else if (!entryEc && entry.is_directory(entryEc) && !entryEc) {
            const std::string name = path.filename().string();
            if (name == ".git" || isExcluded(path, excludes)) {
                it.disable_recursion_pending();
            }
        } else if (!entryEc && entry.is_regular_file(entryEc) && !entryEc &&
                   path.extension() == ".cora") {
            if (!isExcluded(path, excludes)) {
                files.push_back(path);
            }
        }
        it.increment(ec);
        if (ec) {
            errors.push_back("cannot read directory entry under '" +
                             displayPath(dir) + "': " + ec.message());
            ec.clear();
        }
    }
}

/// @brief Resolves input paths and exclusions into a deterministic file list.
[[nodiscard]] inline int collectFiles(
    const std::vector<std::string>& inputs,
    const std::vector<std::string>& excludes, std::vector<fs::path>& files,
    std::vector<std::string>& errors) {
    const bool defaulted = inputs.empty();
    std::vector<std::string> roots = inputs;
    if (defaulted) {
        roots.emplace_back(".");
    }
    int status = 0;
    for (const std::string& raw : roots) {
        const fs::path path = stripEllipsis(raw);
        std::error_code ec;
        const bool exists = fs::exists(path, ec);
        if (ec || !exists) {
            if (defaulted) {
                continue;
            }
            errors.push_back("cannot access '" + raw + "'" +
                             (ec ? ": " + ec.message() : std::string()));
            status = 1;
            continue;
        }
        const bool directory = fs::is_directory(path, ec) && !ec;
        if (directory) {
            if (!isExcluded(path, excludes)) {
                collectDirectory(path, excludes, files, errors);
            }
        } else if (!isExcluded(path, excludes)) {
            files.push_back(path);
        }
    }
    std::sort(files.begin(), files.end(),
              [](const fs::path& left, const fs::path& right) {
                  return displayPath(left) < displayPath(right);
              });
    std::vector<fs::path> unique;
    unique.reserve(files.size());
    std::set<std::string> seen;
    for (const fs::path& file : files) {
        const std::string key = canonicalKey(file);
        if (seen.insert(key).second) {
            unique.push_back(file);
        }
    }
    files = std::move(unique);
    return status;
}

/// @brief Reads a source file completely in binary mode.
[[nodiscard]] inline bool readFile(const fs::path& path, std::string& text,
                                   std::string* error = nullptr) {
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        if (error != nullptr) {
            std::error_code ec;
            const auto status = fs::status(path, ec);
            *error = ec ? ec.message()
                        : (fs::exists(status) ? "permission denied"
                                              : "file does not exist");
        }
        return false;
    }
    std::ostringstream buffer;
    buffer << input.rdbuf();
    if (!input.good() && !input.eof()) {
        if (error != nullptr) {
            *error = "read failed";
        }
        return false;
    }
    text = buffer.str();
    return true;
}

/// @brief Writes a source file completely (used for backups only).
[[nodiscard]] inline bool writeFile(const fs::path& path,
                                    std::string_view text) {
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    if (!output) {
        return false;
    }
    output.write(text.data(), static_cast<std::streamsize>(text.size()));
    output.flush();
    return static_cast<bool>(output);
}

[[nodiscard]] inline std::atomic<std::uint64_t>& tempCounter() {
    static std::atomic<std::uint64_t> counter{0};
    return counter;
}

/// @brief Replaces `target` with `replacement` as atomically as the platform
///        allows.
[[nodiscard]] inline bool replaceFile(const fs::path& replacement,
                                      const fs::path& target,
                                      std::string& error) {
#if defined(_WIN32)
    if (!MoveFileExW(replacement.c_str(), target.c_str(),
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        error = "replace failed (Win32 error " +
                std::to_string(static_cast<unsigned long>(GetLastError())) +
                ")";
        return false;
    }
    return true;
#else
    std::error_code ec;
    fs::rename(replacement, target, ec);
    if (ec) {
        error = ec.message();
        return false;
    }
    return true;
#endif
}

/// @brief Atomically writes `text` to `path`, preserving permissions where
///        supported and cleaning temporary files on any failure.
[[nodiscard]] inline bool atomicWriteFile(const fs::path& path,
                                          std::string_view text,
                                          std::string& error) {
    std::error_code ec;
    const fs::file_status originalStatus = fs::status(path, ec);
    const bool havePermissions =
        !ec && fs::exists(originalStatus) &&
        originalStatus.permissions() != fs::perms::unknown;
    const fs::perms originalPermissions =
        havePermissions ? originalStatus.permissions() : fs::perms::unknown;

    fs::path directory = path.parent_path();
    if (directory.empty()) {
        directory = ".";
    }
    const std::string base = path.filename().string();
    const std::uint64_t stamp =
        static_cast<std::uint64_t>(
            std::chrono::steady_clock::now().time_since_epoch().count()) &
        0xFFFFFFULL;

    fs::path tempPath;
    std::ofstream output;
    bool opened = false;
    for (unsigned attempt = 0; attempt < 128; ++attempt) {
        const std::uint64_t id =
            tempCounter().fetch_add(1, std::memory_order_relaxed);
        tempPath = directory /
                   ("." + base + ".cora-fmt." + std::to_string(stamp) + "." +
                    std::to_string(id) + ".tmp");
        if (fs::exists(tempPath, ec) && !ec) {
            continue;
        }
        output.open(tempPath, std::ios::binary | std::ios::trunc);
        if (output) {
            opened = true;
            break;
        }
    }
    if (!opened) {
        error = "cannot create temporary file in '" + displayPath(directory) +
                "'";
        return false;
    }

    output.write(text.data(), static_cast<std::streamsize>(text.size()));
    output.flush();
    const bool wroteOk = static_cast<bool>(output);
    output.close();
    if (!wroteOk || output.fail()) {
        std::error_code removeEc;
        fs::remove(tempPath, removeEc);
        error = "cannot write temporary file '" + displayPath(tempPath) + "'";
        return false;
    }

    if (havePermissions) {
        std::error_code permEc;
        fs::permissions(tempPath, originalPermissions, fs::perm_options::replace,
                        permEc);
        if (permEc) {
            // Some filesystems cannot set permissions; replacement is still
            // safe, so continue while preserving original mode where possible.
            fs::permissions(tempPath, originalPermissions,
                            fs::perm_options::add, permEc);
        }
    }

    std::string replaceError;
    if (!replaceFile(tempPath, path, replaceError)) {
        std::error_code removeEc;
        fs::remove(tempPath, removeEc);
        error = replaceError;
        return false;
    }
    return true;
}

/// @brief Splits text into lines without terminators.
[[nodiscard]] inline std::vector<std::string> splitLines(
    std::string_view text) {
    std::vector<std::string> lines;
    std::size_t index = 0;
    while (index < text.size()) {
        std::size_t end = index;
        while (end < text.size() && text[end] != '\r' && text[end] != '\n') {
            ++end;
        }
        lines.emplace_back(text.substr(index, end - index));
        if (end >= text.size()) {
            break;
        }
        if (text[end] == '\r' && end + 1 < text.size() &&
            text[end + 1] == '\n') {
            index = end + 2;
        } else {
            index = end + 1;
        }
    }
    return lines;
}

/// @brief Renders a unified diff containing all changed regions.
[[nodiscard]] inline std::string unifiedDiff(std::string_view path,
                                             std::string_view before,
                                             std::string_view after) {
    const std::vector<std::string> oldLines = splitLines(before);
    const std::vector<std::string> newLines = splitLines(after);
    std::size_t prefix = 0;
    while (prefix < oldLines.size() && prefix < newLines.size() &&
           oldLines[prefix] == newLines[prefix]) {
        ++prefix;
    }
    std::size_t oldSuffix = oldLines.size();
    std::size_t newSuffix = newLines.size();
    while (oldSuffix > prefix && newSuffix > prefix &&
           oldLines[oldSuffix - 1] == newLines[newSuffix - 1]) {
        --oldSuffix;
        --newSuffix;
    }
    if (prefix == oldLines.size() && prefix == newLines.size()) {
        return {};
    }
    constexpr std::size_t kContext = 3;
    const std::size_t oldBegin = prefix > kContext ? prefix - kContext : 0;
    const std::size_t oldEnd = std::min(oldLines.size(), oldSuffix + kContext);
    const std::size_t newBegin = prefix > kContext ? prefix - kContext : 0;
    const std::size_t newEnd = std::min(newLines.size(), newSuffix + kContext);

    const std::size_t oldCount = oldEnd - oldBegin;
    const std::size_t newCount = newEnd - newBegin;
    const std::size_t oldStartDisplay =
        oldCount == 0 ? oldBegin : oldBegin + 1;
    const std::size_t newStartDisplay =
        newCount == 0 ? newBegin : newBegin + 1;

    std::string out;
    out += "--- " + std::string(path) + "\n";
    out += "+++ " + std::string(path) + "\n";
    out += "@@ -" + std::to_string(oldStartDisplay) + "," +
           std::to_string(oldCount) + " +" +
           std::to_string(newStartDisplay) + "," +
           std::to_string(newCount) + " @@\n";
    for (std::size_t i = oldBegin; i < prefix; ++i) {
        out += ' ';
        out += oldLines[i];
        out += '\n';
    }
    for (std::size_t i = prefix; i < oldSuffix; ++i) {
        out += '-';
        out += oldLines[i];
        out += '\n';
    }
    for (std::size_t i = prefix; i < newSuffix; ++i) {
        out += '+';
        out += newLines[i];
        out += '\n';
    }
    const std::size_t oldContextAfter =
        std::min(kContext, oldLines.size() - oldSuffix);
    for (std::size_t i = 0; i < oldContextAfter; ++i) {
        out += ' ';
        out += oldLines[oldSuffix + i];
        out += '\n';
    }
    return out;
}

/// @brief Computes a one-based line and column for a byte offset.
inline void lineColumn(std::string_view source, std::size_t offset,
                       std::size_t& line, std::size_t& column) {
    line = 1;
    column = 1;
    offset = std::min(offset, source.size());
    for (std::size_t i = 0; i < offset; ++i) {
        if (source[i] == '\n') {
            ++line;
            column = 1;
        } else if (source[i] != '\r') {
            ++column;
        }
    }
}

/// @brief Returns a printable severity label.
[[nodiscard]] inline std::string_view severityName(diag::Severity severity) {
    switch (severity) {
        case diag::Severity::Ignored:
            return "ignored";
        case diag::Severity::Remark:
            return "remark";
        case diag::Severity::Note:
            return "note";
        case diag::Severity::Help:
            return "help";
        case diag::Severity::Warning:
            return "warning";
        case diag::Severity::Error:
            return "error";
        case diag::Severity::Fatal:
            return "fatal error";
    }
    return "error";
}

/// @brief Renders one formatter diagnostic with path and location.
[[nodiscard]] inline std::string renderDiagnostic(
    std::string_view display, std::string_view source,
    const fmt::FormatDiagnostic& diagnostic) {
    std::size_t line = 1;
    std::size_t column = 1;
    lineColumn(source, diagnostic.startOffset, line, column);
    return std::string(display) + ":" + std::to_string(line) + ":" +
           std::to_string(column) + ": " + std::string(severityName(diagnostic.severity)) +
           ": " + diagnostic.message + "\n";
}

/// @brief Parses a boolean configuration value.
[[nodiscard]] inline bool parseBool(std::string_view value, bool& out) {
    std::string lowered;
    lowered.reserve(value.size());
    for (const char ch : value) {
        lowered.push_back(ch >= 'A' && ch <= 'Z'
                              ? static_cast<char>(ch - 'A' + 'a')
                              : ch);
    }
    if (lowered == "true" || lowered == "1" || lowered == "yes") {
        out = true;
        return true;
    }
    if (lowered == "false" || lowered == "0" || lowered == "no") {
        out = false;
        return true;
    }
    return false;
}

/// @brief Removes matching single or double quotes around a config value.
[[nodiscard]] inline std::string_view unquote(std::string_view value) {
    if (value.size() >= 2 &&
        ((value.front() == '"' && value.back() == '"') ||
         (value.front() == '\'' && value.back() == '\''))) {
        return value.substr(1, value.size() - 2);
    }
    return value;
}

/// @brief Parses an unsigned decimal width.
[[nodiscard]] inline bool parseUnsigned(std::string_view value,
                                        unsigned& out) {
    if (value.empty()) {
        return false;
    }
    unsigned parsed = 0;
    for (const char ch : value) {
        if (ch < '0' || ch > '9') {
            return false;
        }
        parsed = parsed * 10 + static_cast<unsigned>(ch - '0');
        if (parsed > 100000) {
            return false;
        }
    }
    out = parsed;
    return true;
}

/// @brief Applies one `KEY=VALUE` formatter configuration entry.
inline bool applyConfigEntry(fmt::FormatOptions& options, std::string_view key,
                             std::string_view rawValue, std::string& error) {
    key = trim(key);
    const std::string_view value = unquote(trim(rawValue));
    if (key == "tab_spaces" || key == "indent_width") {
        unsigned width = 0;
        if (!parseUnsigned(value, width)) {
            error = "invalid value for '" + std::string(key) + "'";
            return false;
        }
        options.indentWidth = width;
        return true;
    }
    if (key == "line_width" || key == "max_width") {
        unsigned width = 0;
        if (!parseUnsigned(value, width)) {
            error = "invalid value for '" + std::string(key) + "'";
            return false;
        }
        options.lineWidth = width;
        return true;
    }
    if (key == "hard_tabs") {
        bool flag = false;
        if (!parseBool(value, flag)) {
            error = "invalid boolean for 'hard_tabs'";
            return false;
        }
        options.indentStyle = flag ? fmt::FormatOptions::IndentStyle::Tab
                                   : fmt::FormatOptions::IndentStyle::Space;
        return true;
    }
    if (key == "newline_style" || key == "line_ending") {
        std::string lowered;
        for (const char ch : value) {
            lowered.push_back(ch >= 'A' && ch <= 'Z'
                                  ? static_cast<char>(ch - 'A' + 'a')
                                  : ch);
        }
        if (lowered == "unix" || lowered == "lf") {
            options.lineEnding = fmt::FormatOptions::LineEnding::LF;
        } else if (lowered == "windows" || lowered == "crlf") {
            options.lineEnding = fmt::FormatOptions::LineEnding::CRLF;
        } else if (lowered == "auto") {
            options.lineEnding = fmt::FormatOptions::LineEnding::Auto;
        } else {
            error = "invalid value for '" + std::string(key) + "'";
            return false;
        }
        return true;
    }
    if (key == "indent_style") {
        if (!fmt::parseIndentStyle(value, options.indentStyle)) {
            error = "invalid value for 'indent_style'";
            return false;
        }
        return true;
    }
    if (key == "trailing_comma") {
        if (!fmt::parseTrailingComma(value, options.trailingComma)) {
            error = "invalid value for 'trailing_comma'";
            return false;
        }
        return true;
    }
    if (key == "brace_style") {
        if (!fmt::parseBraceStyle(value, options.braceStyle)) {
            error = "invalid value for 'brace_style'";
            return false;
        }
        return true;
    }
    return true;
}

/// @brief Reads a rustfmt-style configuration file into KEY=VALUE entries.
[[nodiscard]] inline bool readConfigFile(
    const fs::path& path, std::vector<std::string>& entries,
    std::string& error) {
    std::string text;
    if (!readFile(path, text)) {
        error = "cannot read config file '" + displayPath(path) + "'";
        return false;
    }
    std::string current;
    const auto flush = [&]() {
        const std::string line(trim(current));
        current.clear();
        if (line.empty() || line.front() == '#' || line.front() == '[') {
            return;
        }
        const std::size_t hash = line.find('#');
        const std::string_view content =
            hash == std::string::npos ? std::string_view(line)
                                      : std::string_view(line).substr(0, hash);
        if (content.find('=') != std::string_view::npos) {
            entries.emplace_back(trim(content));
        }
    };
    for (const char ch : text) {
        if (ch == '\r') {
            continue;
        }
        if (ch == '\n') {
            flush();
        } else {
            current.push_back(ch);
        }
    }
    flush();
    return true;
}

/// @brief Builds the effective configuration from files and KEY=VALUE args.
[[nodiscard]] inline bool loadConfig(const std::string& configPath,
                                     const std::vector<std::string>& overrides,
                                     fmt::FormatOptions& options,
                                     std::string& error) {
    if (!configPath.empty()) {
        std::vector<std::string> entries;
        if (!readConfigFile(fs::path(configPath), entries, error)) {
            return false;
        }
        for (const std::string& entry : entries) {
            const std::size_t equals = entry.find('=');
            if (equals != std::string::npos &&
                !applyConfigEntry(options, std::string_view(entry).substr(0, equals),
                                  std::string_view(entry).substr(equals + 1),
                                  error)) {
                return false;
            }
        }
    }
    for (const std::string& entry : overrides) {
        const std::size_t equals = entry.find('=');
        if (equals == std::string::npos) {
            error = "expected KEY=VALUE in --config, got '" + entry + "'";
            return false;
        }
        if (!applyConfigEntry(options, std::string_view(entry).substr(0, equals),
                              std::string_view(entry).substr(equals + 1),
                              error)) {
            return false;
        }
    }
    return true;
}

/// @brief Escapes a string for XML output.
[[nodiscard]] inline std::string xmlEscape(std::string_view text) {
    std::string escaped;
    escaped.reserve(text.size());
    for (const char ch : text) {
        switch (ch) {
            case '&':
                escaped += "&amp;";
                break;
            case '<':
                escaped += "&lt;";
                break;
            case '>':
                escaped += "&gt;";
                break;
            case '"':
                escaped += "&quot;";
                break;
            case '\'':
                escaped += "&apos;";
                break;
            default:
                escaped += ch;
                break;
        }
    }
    return escaped;
}

/// @brief Reads all of standard input as binary bytes.
inline void readStdin(std::string& text) {
#if defined(_WIN32)
    // Switch stdin/stdout to binary mode so CRLF bytes are not translated
    // while reading source or writing formatted source through pipes.
    (void)_setmode(_fileno(stdin), _O_BINARY);
    (void)_setmode(_fileno(stdout), _O_BINARY);
#endif
    std::ostringstream buffer;
    buffer << std::cin.rdbuf();
    std::cin.clear();
    text = buffer.str();
}

struct FileOutcome {
    std::string display;
    std::string diagnostics;
    std::string diffText;
    std::string formatted;
    bool changed = false;
    bool failed = false;
};

}  // namespace fmt_detail

/// @brief `cora fmt [options] [paths...]`: format Cora source files.
struct Fmt {
    static constexpr Meta meta{"fmt", "Format Cora source files", ""};

    struct Options {
        bool check = false;                ///< Report changes without writing.
        bool diff = false;                 ///< Show unified diffs without writing.
        bool stdinMode = false;            ///< Format standard input to output.
        bool list = false;                 ///< List files whose formatting differs.
        bool write = false;                ///< Explicitly write formatted files.
        bool backup = false;               ///< Save a .orig backup before writing.
        bool failFast = false;             ///< Stop after the first file failure.
        bool printConfig = false;          ///< Print effective configuration.
        bool version = false;              ///< Print version information.
        bool recursive = false;            ///< Compatibility flag (directories recurse).
        std::string emit;                  ///< Legacy output mode.
        std::string configPath;            ///< Configuration file path.
        std::vector<std::string> config;   ///< KEY=VALUE overrides.
        std::string indentStyle;           ///< CLI indent style when set.
        int indentWidth = -1;              ///< CLI indent width when set.
        int lineWidth = -1;                ///< CLI line width when set.
        std::string lineEnding;            ///< CLI line ending when set.
        std::string trailingComma;         ///< CLI trailing comma when set.
        std::string braceStyle;            ///< CLI brace style when set.
        int jobs = 0;                      ///< Worker count; 0 = automatic.
        std::vector<std::string> exclude;  ///< Glob exclusions.
        std::vector<std::string> paths;    ///< Files or directories to format.
    };

    static void declare(argparse::Typed<Options>& cli) {
        cli.add(&Options::check, "--check")
            .action("store_true")
            .help("Check formatting without writing files (exit 1 if changes are needed)");
        cli.add(&Options::diff, "--diff")
            .action("store_true")
            .help("Display unified diffs without modifying files");
        cli.add(&Options::stdinMode, "--stdin")
            .action("store_true")
            .help("Read source from standard input and write formatted output to stdout");
        cli.add(&Options::exclude, "--exclude")
            .metavar("GLOB")
            .action("append")
            .help("Exclude paths matching GLOB (repeatable)");
        cli.add(&Options::indentStyle, "--indent-style")
            .metavar("STYLE")
            .choices({"space", "tab"})
            .help("Indentation style: space or tab (default: space)");
        cli.add(&Options::indentWidth, "--indent-width")
            .metavar("NUMBER")
            .help("Indentation width in columns (default: 4, range 1..16)");
        cli.add(&Options::lineWidth, "--line-width")
            .metavar("NUMBER")
            .help("Maximum output line width in display columns (default: 100)");
        cli.add(&Options::lineEnding, "--line-ending")
            .metavar("STYLE")
            .choices({"auto", "lf", "crlf"})
            .help("Line endings: auto, lf, or crlf (default: auto)");
        cli.add(&Options::trailingComma, "--trailing-comma")
            .metavar("POLICY")
            .choices({"preserve", "always", "never"})
            .help("Trailing comma policy: preserve, always, or never (default: preserve)");
        cli.add(&Options::braceStyle, "--brace-style")
            .metavar("STYLE")
            .choices({"same-line", "next-line"})
            .help("Opening brace placement: same-line or next-line (default: same-line)");
        cli.add(&Options::list, "-l", "--list")
            .action("store_true")
            .help("List files whose formatting differs (does not write)");
        cli.add(&Options::write, "-w", "--write")
            .action("store_true")
            .help("Write formatted output back to each file (default)");
        cli.add(&Options::backup, "--backup")
            .action("store_true")
            .help("Create a .orig backup before overwriting a file");
        cli.add(&Options::failFast, "--fail-fast")
            .action("store_true")
            .help("Stop scheduling new files after the first failure");
        cli.add(&Options::recursive, "-R", "--recursive")
            .action("store_true")
            .help("Recurse into directories (directories are recursive by default)");
        cli.add(&Options::jobs, "-j", "--jobs")
            .metavar("N")
            .help("Worker count for formatting multiple files (0 = automatic)");
        cli.add(&Options::emit, "--emit")
            .metavar("MODE")
            .choices({"files", "stdout", "diff", "checkstyle"})
            .help("Legacy output mode: files, stdout, diff, or checkstyle");
        cli.add(&Options::configPath, "--config-path")
            .metavar("PATH")
            .help("Read KEY=VALUE configuration from PATH");
        cli.add(&Options::config, "--config")
            .metavar("KEY=VALUE")
            .action("append")
            .help("Override one formatting option (repeatable)");
        cli.add(&Options::printConfig, "--print-config")
            .action("store_true")
            .help("Print effective formatting configuration and exit");
        cli.add(&Options::version, "-V", "--version")
            .action("store_true")
            .help("Print version information and exit");
        cli.add(&Options::paths, "paths")
            .nargs('*')
            .help("Files or directories to format (default: current directory)");
        cli.parser().epilog(
            "Examples:\n"
            "  cora fmt src/\n"
            "  cora fmt --check .\n"
            "  cora fmt --diff src/main.cora\n"
            "  cora fmt --indent-style tab --indent-width 2 src/\n"
            "  cora fmt --exclude \"build/**\" .\n"
            "  cat main.cora | cora fmt --stdin");
    }

    static int run(const Options& options, Env& env) {
        if (options.version) {
            env.out << driver_version() << '\n';
            return 0;
        }

        // ── Resolve and validate formatting options ──────────────────────
        fmt::FormatOptions formatOptions;
        std::string configError;
        if (!fmt_detail::loadConfig(options.configPath, options.config,
                                    formatOptions, configError)) {
            env.err << "fmt: error: " << configError << '\n';
            return 2;
        }
        std::string optionError;
        if (!options.indentStyle.empty() &&
            !fmt::parseIndentStyle(options.indentStyle,
                                   formatOptions.indentStyle)) {
            optionError = "invalid --indent-style value '" + options.indentStyle +
                          "'";
        }
        if (optionError.empty() && options.indentWidth >= 0) {
            if (options.indentWidth == 0 || options.indentWidth > 16) {
                optionError = "--indent-width must be between 1 and 16";
            } else {
                formatOptions.indentWidth =
                    static_cast<unsigned>(options.indentWidth);
            }
        }
        if (optionError.empty() && options.lineWidth >= 0) {
            if (options.lineWidth < 20 || options.lineWidth > 10000) {
                optionError = "--line-width must be between 20 and 10000";
            } else {
                formatOptions.lineWidth =
                    static_cast<unsigned>(options.lineWidth);
            }
        }
        if (optionError.empty() && !options.lineEnding.empty() &&
            !fmt::parseLineEnding(options.lineEnding,
                                  formatOptions.lineEnding)) {
            optionError = "invalid --line-ending value '" + options.lineEnding +
                          "'";
        }
        if (optionError.empty() && !options.trailingComma.empty() &&
            !fmt::parseTrailingComma(options.trailingComma,
                                     formatOptions.trailingComma)) {
            optionError = "invalid --trailing-comma value '" +
                          options.trailingComma + "'";
        }
        if (optionError.empty() && !options.braceStyle.empty() &&
            !fmt::parseBraceStyle(options.braceStyle,
                                  formatOptions.braceStyle)) {
            optionError = "invalid --brace-style value '" + options.braceStyle +
                          "'";
        }
        if (optionError.empty()) {
            std::string validation;
            if (!fmt::validateOptions(formatOptions, validation)) {
                optionError = validation;
            }
        }
        if (optionError.empty() && options.jobs < 0) {
            optionError = "--jobs must be non-negative";
        }
        if (optionError.empty() && options.stdinMode &&
            !options.paths.empty()) {
            optionError = "--stdin cannot be combined with file paths";
        }
        if (!optionError.empty()) {
            env.err << "fmt: error: " << optionError << '\n';
            return 2;
        }

        if (options.printConfig) {
            env.out << "indent_style = "
                    << fmt::toString(formatOptions.indentStyle) << '\n'
                    << "indent_width = " << formatOptions.indentWidth << '\n'
                    << "line_width = " << formatOptions.lineWidth << '\n'
                    << "line_ending = "
                    << fmt::toString(formatOptions.lineEnding) << '\n'
                    << "trailing_comma = "
                    << fmt::toString(formatOptions.trailingComma) << '\n'
                    << "brace_style = "
                    << fmt::toString(formatOptions.braceStyle) << '\n';
            return 0;
        }

        // ── Standard input mode ──────────────────────────────────────────
        if (options.stdinMode) {
            std::string input;
            fmt_detail::readStdin(input);
            const fmt::FormatResult result =
                fmt::format(input, formatOptions);
            for (const fmt::FormatDiagnostic& diagnostic : result.diagnostics) {
                env.err << fmt_detail::renderDiagnostic("<stdin>", input,
                                                        diagnostic);
            }
            if (!result.success) {
                return 1;
            }
            env.out << result.output;
            env.out.flush();
            if (options.check && result.changed) {
                return 1;
            }
            return 0;
        }

        // ── File discovery ───────────────────────────────────────────────
        std::vector<fmt_detail::fs::path> files;
        std::vector<std::string> discoveryErrors;
        const int discoveryStatus = fmt_detail::collectFiles(
            options.paths, options.exclude, files, discoveryErrors);
        for (const std::string& message : discoveryErrors) {
            env.err << "fmt: error: " << message << '\n';
        }
        if (discoveryStatus != 0) {
            return 1;
        }

        const std::string emitMode =
            options.emit.empty() ? std::string("files") : options.emit;
        const bool stdoutMode = emitMode == "stdout";
        const bool diffMode =
            options.diff || emitMode == "diff";
        const bool checkstyle = emitMode == "checkstyle";
        const bool listMode = options.list;
        const bool checkMode =
            options.check || checkstyle || listMode || diffMode;
        const bool writeMode = !checkMode && !stdoutMode;

        // ── Parallel processing ──────────────────────────────────────────
        std::vector<fmt_detail::FileOutcome> outcomes(files.size());
        std::atomic<std::size_t> nextIndex{0};
        std::atomic<bool> abortRequested{false};
        std::mutex writeMutex;

        const unsigned hardware = std::thread::hardware_concurrency();
        std::size_t workerCount =
            options.jobs > 0
                ? static_cast<std::size_t>(options.jobs)
                : (hardware == 0 ? 1 : static_cast<std::size_t>(hardware));
        if (workerCount == 0) {
            workerCount = 1;
        }
        if (workerCount > files.size() && !files.empty()) {
            workerCount = files.size();
        }

        const auto processFile = [&](std::size_t index) {
            const fmt_detail::fs::path& path = files[index];
            fmt_detail::FileOutcome& outcome = outcomes[index];
            outcome.display = fmt_detail::displayPath(path);

            std::string original;
            std::string readError;
            if (!fmt_detail::readFile(path, original, &readError)) {
                outcome.failed = true;
                outcome.diagnostics = "fmt: error: cannot read '" +
                                      outcome.display + "'" +
                                      (readError.empty()
                                           ? std::string()
                                           : ": " + readError) +
                                      "\n";
                if (options.failFast) {
                    abortRequested.store(true);
                }
                return;
            }

            const fmt::FormatResult result =
                fmt::format(original, formatOptions);
            for (const fmt::FormatDiagnostic& diagnostic : result.diagnostics) {
                outcome.diagnostics += fmt_detail::renderDiagnostic(
                    outcome.display, original, diagnostic);
            }
            if (!result.success) {
                outcome.failed = true;
                if (options.failFast) {
                    abortRequested.store(true);
                }
                return;
            }
            outcome.changed = result.changed;
            if (stdoutMode) {
                outcome.formatted = result.output;
                return;
            }
            if (!result.changed) {
                return;
            }
            if (diffMode) {
                outcome.diffText = fmt_detail::unifiedDiff(
                    outcome.display, original, result.output);
            }
            if (!writeMode) {
                return;
            }

            std::lock_guard<std::mutex> writeLock(writeMutex);
            if (options.backup) {
                fmt_detail::fs::path backup = path;
                backup += ".orig";
                if (!fmt_detail::writeFile(backup, original)) {
                    outcome.failed = true;
                    outcome.diagnostics +=
                        "fmt: error: cannot write backup for '" +
                        outcome.display + "'\n";
                    if (options.failFast) {
                        abortRequested.store(true);
                    }
                    return;
                }
            }
            std::string writeError;
            if (!fmt_detail::atomicWriteFile(path, result.output,
                                             writeError)) {
                outcome.failed = true;
                outcome.diagnostics += "fmt: error: cannot write '" +
                                       outcome.display + "'" +
                                       (writeError.empty()
                                            ? std::string()
                                            : ": " + writeError) +
                                       "\n";
                if (options.failFast) {
                    abortRequested.store(true);
                }
            }
        };

        if (!files.empty()) {
            if (workerCount <= 1) {
                for (std::size_t i = 0; i < files.size(); ++i) {
                    if (abortRequested.load()) {
                        break;
                    }
                    processFile(i);
                }
            } else {
                cora::core::WorkerPool pool(workerCount);
                for (std::size_t worker = 0; worker < workerCount; ++worker) {
                    pool.submit([&]() {
                        for (;;) {
                            if (abortRequested.load()) {
                                return;
                            }
                            const std::size_t index =
                                nextIndex.fetch_add(1);
                            if (index >= files.size()) {
                                return;
                            }
                            processFile(index);
                        }
                    });
                }
                pool.wait_idle();
            }
        }

        // ── Deterministic reporting in discovery order ───────────────────
        bool anyChanged = false;
        bool anyFailure = false;
        std::ostringstream checkstyleXml;
        if (checkstyle) {
            checkstyleXml << "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
                          << "<checkstyle version=\"4.3\">\n";
        }
        for (const fmt_detail::FileOutcome& outcome : outcomes) {
            if (!outcome.diagnostics.empty()) {
                env.err << outcome.diagnostics;
            }
            if (outcome.failed) {
                anyFailure = true;
                continue;
            }
            if (stdoutMode) {
                env.out << outcome.formatted;
                if (outcome.changed) {
                    anyChanged = true;
                }
                continue;
            }
            if (!outcome.changed) {
                continue;
            }
            anyChanged = true;
            if (listMode) {
                env.out << outcome.display << '\n';
            }
            if (checkMode && !listMode && !diffMode && !checkstyle) {
                env.out << outcome.display << '\n';
            }
            if (diffMode && !outcome.diffText.empty()) {
                env.out << outcome.diffText;
            }
            if (checkstyle) {
                checkstyleXml << "  <file name=\""
                              << fmt_detail::xmlEscape(outcome.display)
                              << "\">\n"
                              << "    <error line=\"1\" column=\"1\" "
                                 "severity=\"warning\" message=\"File is not "
                                 "formatted\" source=\"cora.fmt\"/>\n"
                              << "  </file>\n";
            }
            if (writeMode && env.verbosity > 0 && !env.quiet) {
                env.out << "Formatted " << outcome.display << '\n';
            }
        }
        if (checkstyle) {
            checkstyleXml << "</checkstyle>\n";
            env.out << checkstyleXml.str();
        }

        if (anyFailure) {
            return 1;
        }
        if ((options.check || options.diff || listMode || checkstyle ||
             discoveryStatus != 0) &&
            anyChanged) {
            return 1;
        }
        return 0;
    }
};

}  // namespace cora::driver

#endif  // CORA_DRIVER_COMMANDS_FMT_H
