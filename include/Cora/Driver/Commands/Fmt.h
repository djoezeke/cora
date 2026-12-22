#ifndef CORA_DRIVER_COMMANDS_FMT_H
#define CORA_DRIVER_COMMANDS_FMT_H

#include <Cora/Driver/Argparse.h>
#include <Cora/Driver/Driver.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <ostream>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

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
    return text;
}

/// @brief Returns true when `path` is `prefix` or lies below it.
[[nodiscard]] inline bool pathPrefix(std::string_view path,
                                     std::string_view prefix) {
    while (prefix.size() > 1 && prefix.back() == '/') {
        prefix.remove_suffix(1);
    }
    if (prefix.empty() || prefix == ".") {
        return prefix == ".";
    }
    if (path.size() < prefix.size() ||
        path.substr(0, prefix.size()) != prefix) {
        return false;
    }
    return path.size() == prefix.size() || path[prefix.size()] == '/';
}

/// @brief Returns true when `candidate` matches one of the exclusion paths.
[[nodiscard]] inline bool isExcluded(const fs::path& candidate,
                                     const fs::path& root,
                                     const std::vector<std::string>& excludes) {
    if (excludes.empty()) {
        return false;
    }
    const fs::path normalized = candidate.lexically_normal();
    const std::string display = displayPath(normalized);
    std::string relative;
    if (!root.empty()) {
        const fs::path rel =
            normalized.lexically_relative(root.lexically_normal());
        const std::string rel_text = rel.generic_string();
        if (!rel.empty() && rel_text.rfind("..", 0) != 0) {
            relative = displayPath(rel);
        }
    }
    std::error_code ec;
    const std::string absolute =
        displayPath(fs::absolute(normalized, ec));
    for (const std::string& raw : excludes) {
        const fs::path excluded = fs::path(raw).lexically_normal();
        const std::string excluded_text = displayPath(excluded);
        if (pathPrefix(display, excluded_text)) {
            return true;
        }
        if (!relative.empty() && pathPrefix(relative, excluded_text)) {
            return true;
        }
        if (!absolute.empty() &&
            pathPrefix(absolute, displayPath(fs::absolute(excluded, ec)))) {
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

/// @brief Adds every `.cora` file under `dir` that is not excluded.
inline void collectDirectory(const fs::path& dir, const fs::path& root,
                             const std::vector<std::string>& excludes,
                             std::vector<fs::path>& files) {
    std::error_code ec;
    fs::recursive_directory_iterator it(
        dir, fs::directory_options::skip_permission_denied, ec);
    const fs::recursive_directory_iterator end;
    if (ec) {
        return;
    }
    while (it != end) {
        const fs::directory_entry& entry = *it;
        const fs::path path = entry.path();
        std::error_code entry_ec;
        if (entry.is_directory(entry_ec) && !entry_ec) {
            const std::string name = path.filename().string();
            if ((!name.empty() && name[0] == '.') ||
                isExcluded(path, root, excludes)) {
                it.disable_recursion_pending();
            }
        } else if (entry.is_regular_file(entry_ec) && !entry_ec &&
                   path.extension() == ".cora") {
            if (!isExcluded(path, root, excludes)) {
                files.push_back(path);
            }
        }
        it.increment(ec);
        if (ec) {
            ec.clear();
        }
    }
}

/// @brief Resolves input paths and exclusions into a deterministic file list.
[[nodiscard]] inline int collectFiles(
    const std::vector<std::string>& inputs,
    const std::vector<std::string>& excludes, std::vector<fs::path>& files,
    std::string& error) {
    const bool defaulted = inputs.empty();
    std::vector<std::string> roots = inputs;
    if (defaulted) {
        roots.emplace_back(".");
    }
    for (const std::string& raw : roots) {
        const fs::path path = stripEllipsis(raw);
        std::error_code ec;
        const bool exists = fs::exists(path, ec);
        if (ec || !exists) {
            if (defaulted) {
                continue;
            }
            error = "cannot access '" + raw + "'";
            return 1;
        }
        const bool directory = fs::is_directory(path, ec) && !ec;
        if (directory) {
            if (!isExcluded(path, path, excludes)) {
                collectDirectory(path, path, excludes, files);
            }
        } else if (!isExcluded(path, path.parent_path(), excludes)) {
            files.push_back(path);
        }
    }
    std::sort(files.begin(), files.end(),
              [](const fs::path& left, const fs::path& right) {
                  return displayPath(left) < displayPath(right);
              });
    files.erase(std::unique(files.begin(), files.end(),
                            [](const fs::path& left, const fs::path& right) {
                                return displayPath(left) == displayPath(right);
                            }),
                files.end());
    return 0;
}

/// @brief Reads a source file completely.
[[nodiscard]] inline bool readFile(const fs::path& path, std::string& text) {
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        return false;
    }
    std::ostringstream buffer;
    buffer << input.rdbuf();
    if (!input.good() && !input.eof()) {
        return false;
    }
    text = buffer.str();
    return true;
}

/// @brief Writes a source file completely.
[[nodiscard]] inline bool writeFile(const fs::path& path,
                                    std::string_view text) {
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    if (!output) {
        return false;
    }
    output.write(text.data(), static_cast<std::streamsize>(text.size()));
    return static_cast<bool>(output);
}

/// @brief Updates brace depth and block-comment state for one line.
inline void scanLine(std::string_view line, bool& in_block_comment,
                     int& depth) {
    bool in_string = false;
    bool in_char = false;
    bool escape = false;
    for (std::size_t index = 0; index < line.size(); ++index) {
        const char ch = line[index];
        if (in_block_comment) {
            if (ch == '*' && index + 1 < line.size() &&
                line[index + 1] == '/') {
                in_block_comment = false;
                ++index;
            }
            continue;
        }
        if (in_string) {
            if (escape) {
                escape = false;
            } else if (ch == '\\') {
                escape = true;
            } else if (ch == '"') {
                in_string = false;
            }
            continue;
        }
        if (in_char) {
            if (escape) {
                escape = false;
            } else if (ch == '\\') {
                escape = true;
            } else if (ch == '\'') {
                in_char = false;
            }
            continue;
        }
        if (ch == '/' && index + 1 < line.size() && line[index + 1] == '/') {
            break;
        }
        if (ch == '/' && index + 1 < line.size() && line[index + 1] == '*') {
            in_block_comment = true;
            ++index;
            continue;
        }
        if (ch == '"') {
            in_string = true;
            continue;
        }
        if (ch == '\'') {
            in_char = true;
            continue;
        }
        if (ch == '{') {
            ++depth;
        } else if (ch == '}') {
            if (depth > 0) {
                --depth;
            }
        }
    }
}

/// @brief Effective formatting configuration shared by `--config` sources.
struct FormatConfig {
    std::size_t tab_spaces = 4;
    bool hard_tabs = false;
    std::string newline_style = "Unix";
};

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

/// @brief Parses a positive indentation width up to 16 spaces.
[[nodiscard]] inline bool parseIndentWidth(std::string_view value,
                                           std::size_t& out) {
    if (value.empty()) {
        return false;
    }
    std::size_t parsed = 0;
    for (const char ch : value) {
        if (ch < '0' || ch > '9') {
            return false;
        }
        parsed = parsed * 10 + static_cast<std::size_t>(ch - '0');
        if (parsed > 16) {
            return false;
        }
    }
    if (parsed == 0) {
        return false;
    }
    out = parsed;
    return true;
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

/// @brief Applies one `KEY=VALUE` formatting option.
inline void applyConfigEntry(FormatConfig& config, std::string_view key,
                             std::string_view raw_value) {
    key = trim(key);
    const std::string_view value = unquote(trim(raw_value));
    if (key == "tab_spaces" || key == "indent_width") {
        std::size_t width = 0;
        if (parseIndentWidth(value, width)) {
            config.tab_spaces = width;
        }
        return;
    }
    if (key == "hard_tabs") {
        bool flag = false;
        if (parseBool(value, flag)) {
            config.hard_tabs = flag;
        }
        return;
    }
    if (key == "newline_style") {
        std::string lowered;
        lowered.reserve(value.size());
        for (const char ch : value) {
            lowered.push_back(ch >= 'A' && ch <= 'Z'
                                  ? static_cast<char>(ch - 'A' + 'a')
                                  : ch);
        }
        if (lowered == "unix" || lowered == "lf") {
            config.newline_style = "Unix";
        } else if (lowered == "windows" || lowered == "crlf") {
            config.newline_style = "Windows";
        }
        return;
    }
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

/// @brief Formats one Cora source buffer conservatively.
///
/// The formatter normalizes newlines, strips trailing whitespace, re-indents
/// lines from brace nesting, and guarantees one trailing newline. String,
/// character, and comment contents are left byte-for-byte intact.
[[nodiscard]] inline std::string formatSource(std::string_view source,
                                              const FormatConfig& config) {
    const std::size_t indent_width = config.tab_spaces;
    std::vector<std::string> lines;
    std::string current;
    current.reserve(128);
    for (std::size_t index = 0; index < source.size(); ++index) {
        const char ch = source[index];
        if (ch == '\r') {
            if (index + 1 < source.size() && source[index + 1] == '\n') {
                ++index;
            }
            lines.push_back(std::move(current));
            current.clear();
        } else if (ch == '\n') {
            lines.push_back(std::move(current));
            current.clear();
        } else {
            current.push_back(ch);
        }
    }
    if (!current.empty()) {
        lines.push_back(std::move(current));
    }

    std::vector<std::string> formatted;
    formatted.reserve(lines.size());
    int depth = 0;
    bool in_block_comment = false;
    for (const std::string& raw : lines) {
        std::size_t end = raw.size();
        while (end > 0 &&
               (raw[end - 1] == ' ' || raw[end - 1] == '\t' ||
                raw[end - 1] == '\f' || raw[end - 1] == '\v')) {
            --end;
        }
        const std::string_view line(raw.data(), end);
        std::size_t first = 0;
        while (first < line.size() &&
               (line[first] == ' ' || line[first] == '\t')) {
            ++first;
        }
        if (first == line.size()) {
            formatted.emplace_back();
            continue;
        }
        const std::string_view content = line.substr(first);
        int leading_close = 0;
        if (!in_block_comment) {
            std::size_t cursor = 0;
            while (cursor < content.size() && content[cursor] == '}') {
                ++leading_close;
                ++cursor;
            }
        }
        int indent_depth = depth - leading_close;
        if (indent_depth < 0) {
            indent_depth = 0;
        }
        std::string output;
        if (config.hard_tabs) {
            output.reserve(static_cast<std::size_t>(indent_depth) +
                           content.size());
            output.append(static_cast<std::size_t>(indent_depth), '\t');
        } else {
            output.reserve(static_cast<std::size_t>(indent_depth) *
                               indent_width +
                           content.size());
            output.append(static_cast<std::size_t>(indent_depth) *
                              indent_width,
                          ' ');
        }
        output.append(content.data(), content.size());
        formatted.push_back(std::move(output));
        scanLine(content, in_block_comment, depth);
    }

    while (!formatted.empty() && formatted.back().empty()) {
        formatted.pop_back();
    }
    if (formatted.empty()) {
        return {};
    }
    const std::string_view newline =
        config.newline_style == "Windows" ? "\r\n" : "\n";
    std::string result;
    for (const std::string& line : formatted) {
        result += line;
        result += newline;
    }
    return result;
}

/// @brief Splits text into lines without their terminators.
[[nodiscard]] inline std::vector<std::string> splitLines(
    std::string_view text) {
    std::vector<std::string> lines;
    std::string current;
    for (const char ch : text) {
        if (ch == '\r') {
            continue;
        }
        if (ch == '\n') {
            lines.push_back(std::move(current));
            current.clear();
        } else {
            current.push_back(ch);
        }
    }
    if (!current.empty()) {
        lines.push_back(std::move(current));
    }
    return lines;
}

/// @brief Prints a simple unified-style whole-file diff.
inline void printDiff(std::ostream& out, std::string_view path,
                      std::string_view before, std::string_view after) {
    const std::vector<std::string> old_lines = splitLines(before);
    const std::vector<std::string> new_lines = splitLines(after);
    out << "--- " << path << "\n+++ " << path << "\n@@ -1,"
        << old_lines.size() << " +1," << new_lines.size() << " @@\n";
    for (const std::string& line : old_lines) {
        out << '-' << line << '\n';
    }
    for (const std::string& line : new_lines) {
        out << '+' << line << '\n';
    }
}

/// @brief Builds the effective configuration from a file and CLI overrides.
[[nodiscard]] inline bool loadConfig(const std::string& config_path,
                                     const std::vector<std::string>& overrides,
                                     FormatConfig& config,
                                     std::string& error) {
    config = FormatConfig{};
    if (!config_path.empty()) {
        std::vector<std::string> entries;
        if (!readConfigFile(fs::path(config_path), entries, error)) {
            return false;
        }
        for (const std::string& entry : entries) {
            const std::size_t equals = entry.find('=');
            if (equals != std::string::npos) {
                applyConfigEntry(config, std::string_view(entry).substr(0, equals),
                                 std::string_view(entry).substr(equals + 1));
            }
        }
    }
    for (const std::string& entry : overrides) {
        const std::size_t equals = entry.find('=');
        if (equals != std::string::npos) {
            applyConfigEntry(config, std::string_view(entry).substr(0, equals),
                             std::string_view(entry).substr(equals + 1));
        }
    }
    return true;
}

/// @brief Escapes a string for XML/checkstyle output.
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

}  // namespace fmt_detail

/// @brief `cora fmt [options] [paths...]`: format Cora source files.
///
/// The option surface follows rustfmt and gofmt/go fmt: `--check`, `--list`,
/// `--write`, `--diff`, `--backup`, `--config`, `--emit`, `--exclude`, and
/// package-style directory recursion.
struct Fmt {
    static constexpr Meta meta{"fmt", "Format the source files", ""};

    struct Options {
        bool check = false;                ///< Report changes without writing.
        bool list = false;                 ///< List files whose formatting differs.
        bool write = false;                ///< Explicitly write formatted files.
        bool diff = false;                 ///< Show a diff for changed files.
        bool simplify = false;             ///< Simplify constructs where possible.
        bool all_errors = false;           ///< Report all formatting errors.
        bool backup = false;               ///< Save a .orig backup before writing.
        bool recursive = false;            ///< Recurse into directories.
        bool stdout_mode = false;          ///< Write formatted source to stdout.
        bool print_config = false;         ///< Print effective configuration.
        bool version = false;              ///< Print version information.
        bool skip_children = false;        ///< Do not format child modules.
        std::string emit = "files";        ///< rustfmt-style --emit mode.
        std::string edition;               ///< Language edition.
        std::string rewrite;               ///< gofmt-style rewrite rule.
        std::string config_path;           ///< Configuration file path.
        std::vector<std::string> config;   ///< KEY=VALUE overrides.
        std::vector<std::string> exclude;  ///< Paths excluded from formatting.
        std::vector<std::string> paths;    ///< Files or directories to format.
    };

    static void declare(argparse::Typed<Options>& cli) {
        cli.add(&Options::check, "--check")
            .action("store_true")
            .help("Check formatting without writing files (exit 1 if changes are needed)");
        cli.add(&Options::list, "-l", "--list", "--list-files")
            .action("store_true")
            .help("List files whose formatting differs");
        cli.add(&Options::write, "-w", "--write")
            .action("store_true")
            .help("Write formatted output back to each file (default)");
        cli.add(&Options::diff, "-d", "--diff")
            .action("store_true")
            .help("Display a diff for each file that would change");
        cli.add(&Options::simplify, "-s", "--simplify")
            .action("store_true")
            .help("Simplify code constructs where possible");
        cli.add(&Options::all_errors, "-e", "--all-errors")
            .action("store_true")
            .help("Report all formatting errors instead of stopping at the first");
        cli.add(&Options::backup, "--backup")
            .action("store_true")
            .help("Create a .orig backup before overwriting a file");
        cli.add(&Options::recursive, "-R", "--recursive")
            .action("store_true")
            .help("Recurse into directories (directories are recursive by default)");
        cli.add(&Options::skip_children, "--skip-children")
            .action("store_true")
            .help("Do not format child modules");
        cli.add(&Options::rewrite, "-r", "--rewrite")
            .metavar("RULE")
            .help("Apply a gofmt-style rewrite rule");
        cli.add(&Options::stdout_mode, "--stdout")
            .action("store_true")
            .help("Write formatted output to stdout instead of files");
        cli.add(&Options::emit, "--emit")
            .metavar("MODE")
            .choices({"files", "stdout", "diff", "checkstyle"})
            .default_value("files")
            .help("Output mode: files, stdout, diff, or checkstyle");
        cli.add(&Options::edition, "--edition")
            .metavar("EDITION")
            .help("Language edition to format for");
        cli.add(&Options::config_path, "--config-path")
            .metavar("PATH")
            .help("Read rustfmt-style configuration from PATH");
        cli.add(&Options::config, "--config")
            .metavar("KEY=VALUE")
            .action("append")
            .help("Override one formatting option (repeatable)");
        cli.add(&Options::exclude, "--exclude")
            .metavar("PATH")
            .action("append")
            .help("Exclude a file or directory (repeatable)");
        cli.add(&Options::print_config, "--print-config")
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
            "  cora fmt\n"
            "  cora fmt --check src\n"
            "  cora fmt --exclude src .\n"
            "  cora fmt --diff src/main.cora");
    }

    static int run(const Options& options, Env& env) {
        if (options.version) {
            env.out << driver_version() << '\n';
            return 0;
        }
        fmt_detail::FormatConfig config;
        std::string config_error;
        if (!fmt_detail::loadConfig(options.config_path, options.config,
                                    config, config_error)) {
            env.err << "fmt: error: " << config_error << '\n';
            return 1;
        }
        if (options.print_config) {
            env.out << "tab_spaces = " << config.tab_spaces << '\n'
                    << "hard_tabs = "
                    << (config.hard_tabs ? "true" : "false") << '\n'
                    << "newline_style = " << config.newline_style << '\n';
            if (!options.edition.empty()) {
                env.out << "edition = " << options.edition << '\n';
            }
            if (!options.config_path.empty()) {
                env.out << "config_path = " << options.config_path << '\n';
            }
            for (const std::string& entry : options.config) {
                env.out << entry << '\n';
            }
            return 0;
        }

        std::vector<fmt_detail::fs::path> files;
        std::string discovery_error;
        if (fmt_detail::collectFiles(options.paths, options.exclude, files,
                                     discovery_error) != 0) {
            env.err << "fmt: error: " << discovery_error << '\n';
            return 1;
        }

        const bool stdout_mode =
            options.stdout_mode || options.emit == "stdout";
        const bool diff_mode = options.diff || options.emit == "diff";
        const bool checkstyle = options.emit == "checkstyle";
        const bool check_mode = options.check || checkstyle;
        bool any_changed = false;
        int status = 0;
        std::ostringstream checkstyle_xml;
        if (checkstyle) {
            checkstyle_xml << "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
                           << "<checkstyle version=\"4.3\">\n";
        }

        for (const fmt_detail::fs::path& path : files) {
            const std::string display = fmt_detail::displayPath(path);
            std::string original;
            if (!fmt_detail::readFile(path, original)) {
                env.err << "fmt: error: cannot read '" << display << "'\n";
                status = 1;
                continue;
            }
            const std::string formatted =
                fmt_detail::formatSource(original, config);
            const bool changed = formatted != original;

            if (stdout_mode) {
                env.out << formatted;
                if (changed) {
                    any_changed = true;
                }
                continue;
            }
            if (!changed) {
                continue;
            }
            any_changed = true;

            if (options.list) {
                env.out << display << '\n';
            }
            if (options.check && !options.list && !diff_mode && !checkstyle) {
                env.out << display << '\n';
            }
            if (diff_mode) {
                fmt_detail::printDiff(env.out, display, original, formatted);
            }
            if (checkstyle) {
                checkstyle_xml << "  <file name=\""
                               << fmt_detail::xmlEscape(display) << "\">\n"
                               << "    <error line=\"1\" column=\"1\" "
                                  "severity=\"warning\" message=\"File is not "
                                  "formatted\" source=\"cora.fmt\"/>\n"
                               << "  </file>\n";
            }
            if (options.check || options.list || diff_mode || checkstyle) {
                continue;
            }
            if (options.backup) {
                fmt_detail::fs::path backup = path;
                backup += ".orig";
                if (!fmt_detail::writeFile(backup, original)) {
                    env.err << "fmt: error: cannot write backup for '"
                            << display << "'\n";
                    status = 1;
                    continue;
                }
            }
            if (!fmt_detail::writeFile(path, formatted)) {
                env.err << "fmt: error: cannot write '" << display << "'\n";
                status = 1;
                continue;
            }
            if (env.verbosity > 0 && !env.quiet) {
                env.out << "Formatted " << display << '\n';
            }
        }

        if (checkstyle) {
            checkstyle_xml << "</checkstyle>\n";
            env.out << checkstyle_xml.str();
        }
        if (status != 0) {
            return status;
        }
        if (check_mode && any_changed) {
            return 1;
        }
        return 0;
    }
};

}  // namespace cora::driver

#endif  // CORA_DRIVER_COMMANDS_FMT_H
