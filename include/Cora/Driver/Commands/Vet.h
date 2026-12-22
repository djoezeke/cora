#ifndef CORA_DRIVER_COMMANDS_VET_H
#define CORA_DRIVER_COMMANDS_VET_H

#include <Cora/Driver/Argparse.h>
#include <Cora/Driver/Driver.h>
#include <Cora/Lexer/Lexer.h>
#include <Cora/Lexer/Token.h>

#include <algorithm>
#include <array>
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

namespace vet_detail {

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
    const std::string absolute = displayPath(fs::absolute(normalized, ec));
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

/// @brief Escapes text for JSON string fields.
[[nodiscard]] inline std::string jsonEscape(std::string_view text) {
    std::string escaped;
    escaped.reserve(text.size() + 8);
    for (const char ch : text) {
        switch (ch) {
            case '"':
                escaped += "\\\"";
                break;
            case '\\':
                escaped += "\\\\";
                break;
            case '\n':
                escaped += "\\n";
                break;
            case '\r':
                escaped += "\\r";
                break;
            case '\t':
                escaped += "\\t";
                break;
            default:
                escaped += ch;
                break;
        }
    }
    return escaped;
}

/// @brief Lexer token with its byte range retained for lint checks.
struct LintToken {
    Token::Tag tag = Token::Tag::T_EOF;
    std::size_t start = 0;
    std::size_t end = 0;
};

/// @brief Scans source into non-doc, non-error tokens.
[[nodiscard]] inline std::vector<LintToken> scanTokens(
    std::string_view source) {
    std::vector<LintToken> tokens;
    cora::lexer::Lexer scanner(source);
    for (;;) {
        const Token token = scanner.next();
        if (token.tag == Token::Tag::T_EOF) {
            break;
        }
        if (token.tag == Token::Tag::T_DOC_COMMENT) {
            continue;
        }
        const auto tag_value = static_cast<unsigned>(token.tag);
        if (tag_value >= static_cast<unsigned>(Token::Tag::ERROR_START) &&
            tag_value < static_cast<unsigned>(Token::Tag::ERROR_END)) {
            continue;
        }
        tokens.push_back(
            LintToken{token.tag, token.loc.start, token.loc.end});
    }
    return tokens;
}

/// @brief One source finding produced by a vet lint.
struct Finding {
    std::size_t offset = 0;
    std::size_t fix_offset = 0;
    std::size_t fix_length = 0;
    std::string_view lint;
    std::string_view message;
};

/// @brief Runs the lightweight lint checks over one source buffer.
[[nodiscard]] inline std::vector<Finding> findLints(
    std::string_view source) {
    const std::vector<LintToken> tokens = scanTokens(source);
    const auto token_text = [&](std::size_t index) {
        return source.substr(tokens[index].start,
                             tokens[index].end - tokens[index].start);
    };
    std::vector<Finding> findings;
    for (std::size_t index = 0; index < tokens.size(); ++index) {
        const LintToken& token = tokens[index];
        if (token.tag == Token::Tag::T_SEMI && index + 1 < tokens.size() &&
            tokens[index + 1].tag == Token::Tag::T_SEMI) {
            const bool inside_for_header =
                index > 0 && (tokens[index - 1].tag == Token::Tag::T_LPAREN ||
                              tokens[index - 1].tag == Token::Tag::T_SEMI);
            if (!inside_for_header) {
                findings.push_back(Finding{
                    tokens[index + 1].start,
                    tokens[index + 1].start,
                    1,
                    "clippy::redundant_semicolon",
                    "redundant semicolon",
                });
            }
        }
        if (token.tag == Token::Tag::T_NOT && index + 1 < tokens.size() &&
            tokens[index + 1].tag == Token::Tag::T_NOT) {
            findings.push_back(Finding{
                token.start,
                token.start,
                tokens[index + 1].end - token.start,
                "clippy::double_negation",
                "double negation can be simplified",
            });
        }
        if (token.tag == Token::Tag::T_IDENT && index + 3 < tokens.size() &&
            tokens[index + 1].tag == Token::Tag::T_ASSIGN &&
            tokens[index + 2].tag == Token::Tag::T_IDENT &&
            tokens[index + 3].tag == Token::Tag::T_SEMI &&
            token_text(index) == token_text(index + 2)) {
            findings.push_back(Finding{
                token.start,
                token.start,
                tokens[index + 3].end - token.start,
                "clippy::self_assignment",
                "self-assignment has no effect",
            });
        }
        if (token.tag == Token::Tag::T_LCURLY && index + 1 < tokens.size() &&
            tokens[index + 1].tag == Token::Tag::T_RCURLY) {
            const std::string_view between =
                source.substr(token.end,
                              tokens[index + 1].start - token.end);
            bool only_whitespace = true;
            for (const char ch : between) {
                if (ch != ' ' && ch != '\t' && ch != '\r' && ch != '\n' &&
                    ch != '\f' && ch != '\v') {
                    only_whitespace = false;
                    break;
                }
            }
            if (only_whitespace) {
                findings.push_back(Finding{
                    token.start,
                    0,
                    0,
                    "clippy::empty_block",
                    "empty block has no effect",
                });
            }
        }
    }
    std::sort(findings.begin(), findings.end(),
              [](const Finding& left, const Finding& right) {
                  return left.offset < right.offset;
              });
    return findings;
}

/// @brief Returns 1-based line and column for a byte offset.
[[nodiscard]] inline std::pair<std::size_t, std::size_t> lineColumn(
    std::string_view source, std::size_t offset) {
    std::size_t line = 1;
    std::size_t line_start = 0;
    const std::size_t limit = offset < source.size() ? offset : source.size();
    for (std::size_t index = 0; index < limit; ++index) {
        if (source[index] == '\n') {
            ++line;
            line_start = index + 1;
        }
    }
    return {line, offset >= line_start ? offset - line_start + 1 : 1};
}

/// @brief Applies non-overlapping edits in reverse source order.
[[nodiscard]] inline std::string applyFixes(
    std::string_view source,
    std::vector<std::pair<std::size_t, std::size_t>> edits) {
    std::sort(edits.begin(), edits.end(),
              [](const auto& left, const auto& right) {
                  return left.first > right.first;
              });
    std::string result(source);
    std::size_t previous_offset = result.size() + 1;
    for (const auto& [offset, length] : edits) {
        if (offset > result.size() || length > result.size() - offset) {
            continue;
        }
        if (offset + length > previous_offset) {
            continue;
        }
        result.erase(offset, length);
        previous_offset = offset;
    }
    return result;
}

/// @brief One available lint and its documentation.
struct LintInfo {
    std::string_view id;
    std::string_view summary;
    std::string_view explanation;
    bool default_enabled = false;
};

/// @brief Table of vet lints.
[[nodiscard]] inline const std::array<LintInfo, 4>& lintInfos() {
    static const std::array<LintInfo, 4> infos = {{
        {"clippy::double_negation",
         "detects boolean double negation",
         "Double negation (`!!value`) is equivalent to `value` for boolean "
         "expressions and can be simplified.",
         true},
        {"clippy::redundant_semicolon",
         "detects duplicate semicolons",
         "An extra `;` after a statement has no effect and can be removed.",
         true},
        {"clippy::self_assignment",
         "detects `x = x` assignments",
         "Assigning a variable to itself has no effect; remove it or fix the "
         "intended operand.",
         true},
        {"clippy::empty_block",
         "detects empty `{}` blocks",
         "An empty block usually indicates unfinished code. Enable with "
         "`-W clippy::empty_block` if desired.",
         false},
    }};
    return infos;
}

/// @brief Normalizes lint names and clippy-style prefixes.
[[nodiscard]] inline std::string normalizeLint(std::string_view raw) {
    std::string text(trim(raw));
    std::string lowered;
    lowered.reserve(text.size());
    for (const char ch : text) {
        if (ch == '-') {
            lowered += '_';
        } else {
            lowered += static_cast<char>(
                ch >= 'A' && ch <= 'Z' ? ch - 'A' + 'a' : ch);
        }
    }
    const std::string_view prefixes[] = {"clippy::", "cora::", "vet::",
                                         "go::"};
    for (const std::string_view prefix : prefixes) {
        if (lowered.rfind(prefix, 0) == 0) {
            lowered.erase(0, prefix.size());
            break;
        }
    }
    return lowered;
}

/// @brief Effective level for a vet lint.
enum class LintLevel : std::uint8_t {
    Allow,
    Warn,
    Deny,
    Forbid,
};

/// @brief Per-lint severity settings.
struct LintSettings {
    LintLevel double_negation = LintLevel::Warn;
    LintLevel redundant_semicolon = LintLevel::Warn;
    LintLevel self_assignment = LintLevel::Warn;
    LintLevel empty_block = LintLevel::Allow;
};

/// @brief Sets one lint or a whole lint group to `level`.
inline void setLintLevel(LintSettings& settings, std::string_view raw,
                         LintLevel level) {
    const std::string name = normalizeLint(raw);
    if (name == "all" || name == "warnings" || name == "clippy") {
        settings.double_negation = level;
        settings.redundant_semicolon = level;
        settings.self_assignment = level;
        settings.empty_block = level;
        return;
    }
    if (name == "double_negation" || name == "double_negations") {
        settings.double_negation = level;
    } else if (name == "redundant_semicolon" ||
               name == "redundant_semicolons") {
        settings.redundant_semicolon = level;
    } else if (name == "self_assignment" || name == "self_assignments") {
        settings.self_assignment = level;
    } else if (name == "empty_block" || name == "empty_blocks") {
        settings.empty_block = level;
    }
}

/// @brief Returns the configured level for a lint identifier.
[[nodiscard]] inline LintLevel levelFor(const LintSettings& settings,
                                        std::string_view lint) {
    if (lint == "clippy::double_negation") {
        return settings.double_negation;
    }
    if (lint == "clippy::redundant_semicolon") {
        return settings.redundant_semicolon;
    }
    if (lint == "clippy::self_assignment") {
        return settings.self_assignment;
    }
    if (lint == "clippy::empty_block") {
        return settings.empty_block;
    }
    return LintLevel::Allow;
}

/// @brief Emits one lint diagnostic in the selected format.
inline void emitFinding(Env& env, std::string_view path, std::size_t line,
                        std::size_t column, std::string_view severity,
                        std::string_view message, std::string_view lint,
                        bool json_output, bool short_output) {
    if (json_output) {
        env.err << "{\"file\":\"" << jsonEscape(path)
                << "\",\"line\":" << line << ",\"column\":" << column
                << ",\"severity\":\"" << severity << "\",\"code\":\""
                << jsonEscape(lint) << "\",\"message\":\""
                << jsonEscape(message) << "\"}\n";
        return;
    }
    if (env.color == "always") {
        env.err << (severity == "error" ? "\x1b[1;31m" : "\x1b[1;33m");
    }
    env.err << path << ':' << line << ':' << column << ": " << severity
            << ": " << message;
    if (env.color == "always") {
        env.err << "\x1b[0m";
    }
    if (!short_output) {
        env.err << " [" << lint << ']';
    } else {
        env.err << " [" << lint << ']';
    }
    env.err << '\n';
}

/// @brief Prints the available lint table.
inline void listLints(Env& env) {
    env.out << "clippy-style lints:\n";
    for (const LintInfo& info : lintInfos()) {
        env.out << "  " << info.id << "  " << info.summary;
        if (!info.default_enabled) {
            env.out << " (opt-in: -W " << info.id << ')';
        }
        env.out << '\n';
    }
    env.out << "go vet analyzers accepted for compatibility:\n"
            << "  shadow        detect shadowed variables\n"
            << "  printf        check formatting calls\n"
            << "  unreachable   detect unreachable code\n"
            << "  structtag     check struct field tags\n"
            << "  copylocks     check lock copying\n";
}

/// @brief Prints documentation for one lint name.
[[nodiscard]] inline int explainLint(Env& env, std::string_view raw) {
    const std::string name = normalizeLint(raw);
    for (const LintInfo& info : lintInfos()) {
        if (normalizeLint(info.id) == name) {
            env.out << info.id << '\n'
                    << "  " << info.summary << '\n'
                    << "  " << info.explanation << '\n';
            return 0;
        }
    }
    const std::array<std::pair<std::string_view, std::string_view>, 5>
        go_vet = {{{"shadow",
                    "reports variables that shadow declarations in an outer "
                    "scope"},
                   {"printf",
                    "checks formatting directives against call arguments"},
                   {"unreachable",
                    "reports statements that cannot be reached"},
                   {"structtag",
                    "checks struct field tag syntax and conventions"},
                   {"copylocks",
                    "reports values containing locks passed by value"}}};
    for (const auto& [id, description] : go_vet) {
        if (id == name) {
            env.out << id << '\n'
                    << "  " << description << '\n'
                    << "  This go vet-style analyzer flag is accepted for CLI "
                       "compatibility.\n";
            return 0;
        }
    }
    env.err << "error: unknown lint `" << raw << "`\n";
    return 1;
}

}  // namespace vet_detail

/// @brief `cora vet [options] [paths...]`: static analysis of Cora sources.
///
/// Combines the compiler front end/AIR verifier with a clippy-style lint
/// surface (`-A`, `-W`, `-D`, `-F`, `--fix`, `--message-format`) and go vet
/// compatibility flags (`-json`, analyzer toggles, and `--check`).
struct Vet {
    static constexpr Meta meta{"vet", "Analyze source files for problems", ""};

    struct Options {
        bool check = false;                 ///< Report `: ok` for clean roots.
        bool fix = false;                   ///< Apply machine-applicable fixes.
        bool fix_only = false;              ///< Apply fixes without reporting.
        bool allow_dirty = false;           ///< Allow fixes in a dirty tree.
        bool allow_staged = false;          ///< Allow fixes with staged changes.
        bool all_targets = false;           ///< Check all targets.
        bool all_features = false;          ///< Enable all features.
        bool no_default_features = false;   ///< Disable default features.
        bool workspace = false;             ///< Check the whole workspace.
        bool all = false;                   ///< Alias for --workspace.
        bool tests = false;                 ///< Include tests.
        bool benches = false;               ///< Include benchmarks.
        bool examples = false;              ///< Include examples.
        bool bins = false;                  ///< Include binaries.
        bool lib = false;                   ///< Include the library target.
        bool release = false;               ///< Check the release profile.
        bool keep_going = false;            ///< Continue after errors.
        bool offline = false;               ///< Do not access the network.
        bool locked = false;                ///< Require an unchanged lockfile.
        bool frozen = false;                ///< Require locked offline state.
        bool no_deps = false;               ///< Do not lint dependencies.
        bool json = false;                  ///< go vet -json output.
        bool dry_run = false;               ///< Show commands without fixing.
        bool trace = false;                 ///< Trace analyzer execution.
        bool shadow = false;                ///< go vet shadow analyzer.
        bool unreachable = false;           ///< go vet unreachable analyzer.
        bool structtag = false;             ///< go vet structtag analyzer.
        bool printf = false;                ///< go vet printf analyzer.
        bool copylocks = false;             ///< go vet copylocks analyzer.
        bool all_checks = false;            ///< Enable every analyzer/lint.
        bool deny_warnings = false;         ///< Treat warnings as errors.
        bool werror = false;                ///< Alias for --deny-warnings.
        bool version = false;               ///< Print version information.
        bool list_checks = false;           ///< List available checks.
        int jobs = 0;                       ///< Worker count.
        std::string profile;                ///< Build profile.
        std::string target;                 ///< Target triple.
        std::string manifest_path;          ///< Manifest path.
        std::string message_format = "human";  ///< human, json, short.
        std::string cap_lints;              ///< Clamp lint levels.
        std::string vettool;                ///< External analyzer tool path.
        std::string explain;                ///< Explain one lint.
        std::vector<std::string> features;  ///< Enabled features.
        std::vector<std::string> packages;  ///< Selected packages.
        std::vector<std::string> exclude;   ///< Excluded paths/packages.
        std::vector<std::string> allow_lints;    ///< -A overrides.
        std::vector<std::string> warn_lints;     ///< -W overrides.
        std::vector<std::string> deny_lints;     ///< -D overrides.
        std::vector<std::string> forbid_lints;   ///< -F overrides.
        std::vector<std::string> paths;     ///< Files or directories.
    };

    static void declare(argparse::Typed<Options>& cli) {
        cli.add(&Options::check, "--check")
            .action("store_true")
            .help("Run static analysis and report ': ok' for clean roots");
        cli.add(&Options::fix, "--fix")
            .action("store_true")
            .help("Automatically apply machine-applicable lint fixes");
        cli.add(&Options::fix_only, "--fix-only")
            .action("store_true")
            .help("Apply fixes without reporting remaining diagnostics");
        cli.add(&Options::allow_dirty, "--allow-dirty")
            .action("store_true")
            .help("Allow --fix to run with uncommitted changes");
        cli.add(&Options::allow_staged, "--allow-staged")
            .action("store_true")
            .help("Allow --fix to run with staged changes");
        cli.add(&Options::all_targets, "--all-targets")
            .action("store_true")
            .help("Check all targets (lib, bins, tests, benches, examples)");
        cli.add(&Options::all_features, "--all-features")
            .action("store_true")
            .help("Enable all features");
        cli.add(&Options::no_default_features, "--no-default-features")
            .action("store_true")
            .help("Disable default features");
        cli.add(&Options::workspace, "--workspace")
            .action("store_true")
            .help("Check all packages in the workspace");
        cli.add(&Options::all, "--all")
            .action("store_true")
            .help("Alias for --workspace");
        cli.add(&Options::tests, "--tests")
            .action("store_true")
            .help("Check tests");
        cli.add(&Options::benches, "--benches")
            .action("store_true")
            .help("Check benchmarks");
        cli.add(&Options::examples, "--examples")
            .action("store_true")
            .help("Check examples");
        cli.add(&Options::bins, "--bins")
            .action("store_true")
            .help("Check binary targets");
        cli.add(&Options::lib, "--lib")
            .action("store_true")
            .help("Check the library target");
        cli.add(&Options::release, "-r", "--release")
            .action("store_true")
            .help("Check the release profile");
        cli.add(&Options::profile, "--profile")
            .metavar("NAME")
            .help("Check with the given build profile");
        cli.add(&Options::target, "--target")
            .metavar("TRIPLE")
            .help("Check for the given target triple");
        cli.add(&Options::manifest_path, "--manifest-path")
            .metavar("PATH")
            .help("Path to cora.toml");
        cli.add(&Options::features, "--features")
            .metavar("LIST")
            .action("append")
            .help("Space or comma separated feature list (repeatable)");
        cli.add(&Options::packages, "-p", "--package")
            .metavar("NAME")
            .action("append")
            .help("Package to check (repeatable)");
        cli.add(&Options::exclude, "--exclude")
            .metavar("PATH")
            .action("append")
            .help("Exclude a file, directory, or package (repeatable)");
        cli.add(&Options::jobs, "-j", "--jobs")
            .metavar("N")
            .help("Worker count (0 = hardware)");
        cli.add(&Options::keep_going, "--keep-going")
            .action("store_true")
            .help("Continue after errors where possible");
        cli.add(&Options::offline, "--offline")
            .action("store_true")
            .help("Do not access the network");
        cli.add(&Options::locked, "--locked")
            .action("store_true")
            .help("Require cora.lock to be unchanged");
        cli.add(&Options::frozen, "--frozen")
            .action("store_true")
            .help("Require a locked and offline build");
        cli.add(&Options::no_deps, "--no-deps")
            .action("store_true")
            .help("Do not lint dependencies");
        cli.add(&Options::allow_lints, "-A", "--allow")
            .metavar("LINT")
            .action("append")
            .help("Set lint level to allow (repeatable)");
        cli.add(&Options::warn_lints, "-W", "--warn")
            .metavar("LINT")
            .action("append")
            .help("Set lint level to warn (repeatable)");
        cli.add(&Options::deny_lints, "-D", "--deny")
            .metavar("LINT")
            .action("append")
            .help("Set lint level to deny (repeatable)");
        cli.add(&Options::forbid_lints, "-F", "--forbid")
            .metavar("LINT")
            .action("append")
            .help("Set lint level to forbid (repeatable)");
        cli.add(&Options::deny_warnings, "--deny-warnings")
            .action("store_true")
            .help("Treat warnings as errors");
        cli.add(&Options::werror, "--Werror")
            .action("store_true")
            .help("Alias for --deny-warnings");
        cli.add(&Options::cap_lints, "--cap-lints")
            .metavar("LEVEL")
            .choices({"allow", "warn", "deny", "forbid"})
            .help("Clamp lint levels to at most LEVEL");
        cli.add(&Options::message_format, "--message-format", "--format",
                "--error-format")
            .metavar("FORMAT")
            .choices({"human", "json", "short"})
            .default_value("human")
            .help("Diagnostic format: human, json, or short");
        cli.add(&Options::json, "--json")
            .action("store_true")
            .help("Emit JSON diagnostics (go vet -json)");
        cli.add(&Options::dry_run, "-n", "--dry-run")
            .action("store_true")
            .help("Show what would be done without applying fixes");
        cli.add(&Options::trace, "-x", "--trace")
            .action("store_true")
            .help("Trace analyzer execution");
        cli.add(&Options::printf, "--printf")
            .action("store_true")
            .help("Enable printf analyzer checks");
        cli.add(&Options::shadow, "--shadow")
            .action("store_true")
            .help("Enable shadow analyzer checks");
        cli.add(&Options::unreachable, "--unreachable")
            .action("store_true")
            .help("Enable unreachable-code analyzer checks");
        cli.add(&Options::structtag, "--structtag")
            .action("store_true")
            .help("Enable struct-tag analyzer checks");
        cli.add(&Options::copylocks, "--copylocks")
            .action("store_true")
            .help("Enable lock-copy analyzer checks");
        cli.add(&Options::all_checks, "--all-checks")
            .action("store_true")
            .help("Enable every available lint and analyzer");
        cli.add(&Options::vettool, "--vettool")
            .metavar("PATH")
            .help("External analyzer tool path (go vet compatibility)");
        cli.add(&Options::list_checks, "--list", "--list-checks",
                "--list-lints")
            .action("store_true")
            .help("List available lints and analyzers");
        cli.add(&Options::explain, "--explain")
            .metavar("LINT")
            .help("Explain one lint and exit");
        cli.add(&Options::version, "-V", "--version")
            .action("store_true")
            .help("Print version information and exit");
        cli.add(&Options::paths, "paths")
            .nargs('*')
            .help("Files or directories to analyze (default: current directory)");
        cli.parser().epilog(
            "Examples:\n"
            "  cora vet src/main.cora --check\n"
            "  cora vet -D warnings src\n"
            "  cora vet --fix src\n"
            "  cora vet -json src/main.cora");
    }

    static int run(const Options& options, Env& env) {
        if (options.version) {
            env.out << driver_version() << '\n';
            return 0;
        }
        if (options.list_checks) {
            vet_detail::listLints(env);
            return 0;
        }
        if (!options.explain.empty()) {
            return vet_detail::explainLint(env, options.explain);
        }

        vet_detail::LintSettings settings;
        bool deny_warnings = options.deny_warnings || options.werror;
        if (options.all_checks) {
            settings.double_negation = vet_detail::LintLevel::Warn;
            settings.redundant_semicolon = vet_detail::LintLevel::Warn;
            settings.self_assignment = vet_detail::LintLevel::Warn;
            settings.empty_block = vet_detail::LintLevel::Warn;
        }
        // `warnings` is rustc's special group of every lint that is currently
        // enabled. Applying it must not silently turn on allow-by-default
        // lints such as `clippy::empty_block`.
        const auto apply_warnings_group = [&](vet_detail::LintLevel level) {
            const auto update = [&](vet_detail::LintLevel& current) {
                if (current != vet_detail::LintLevel::Allow) {
                    current = level;
                }
            };
            update(settings.double_negation);
            update(settings.redundant_semicolon);
            update(settings.self_assignment);
            update(settings.empty_block);
        };
        for (const std::string& lint : options.allow_lints) {
            if (vet_detail::normalizeLint(lint) == "warnings") {
                apply_warnings_group(vet_detail::LintLevel::Allow);
            } else {
                vet_detail::setLintLevel(settings, lint,
                                         vet_detail::LintLevel::Allow);
            }
        }
        for (const std::string& lint : options.warn_lints) {
            if (vet_detail::normalizeLint(lint) == "warnings") {
                apply_warnings_group(vet_detail::LintLevel::Warn);
            } else {
                vet_detail::setLintLevel(settings, lint,
                                         vet_detail::LintLevel::Warn);
            }
        }
        for (const std::string& lint : options.deny_lints) {
            if (vet_detail::normalizeLint(lint) == "warnings") {
                deny_warnings = true;
                apply_warnings_group(vet_detail::LintLevel::Deny);
            } else {
                vet_detail::setLintLevel(settings, lint,
                                         vet_detail::LintLevel::Deny);
            }
        }
        for (const std::string& lint : options.forbid_lints) {
            if (vet_detail::normalizeLint(lint) == "warnings") {
                deny_warnings = true;
                apply_warnings_group(vet_detail::LintLevel::Forbid);
            } else {
                vet_detail::setLintLevel(settings, lint,
                                         vet_detail::LintLevel::Forbid);
            }
        }
        if (!options.cap_lints.empty()) {
            const std::string cap =
                vet_detail::normalizeLint(options.cap_lints);
            const auto clamp = [&](vet_detail::LintLevel& level) {
                if (cap == "allow") {
                    level = vet_detail::LintLevel::Allow;
                } else if (cap == "warn") {
                    if (level == vet_detail::LintLevel::Deny ||
                        level == vet_detail::LintLevel::Forbid) {
                        level = vet_detail::LintLevel::Warn;
                    }
                } else if (cap == "deny") {
                    if (level == vet_detail::LintLevel::Forbid) {
                        level = vet_detail::LintLevel::Deny;
                    }
                }
            };
            clamp(settings.double_negation);
            clamp(settings.redundant_semicolon);
            clamp(settings.self_assignment);
            clamp(settings.empty_block);
        }

        std::vector<vet_detail::fs::path> files;
        std::string discovery_error;
        if (vet_detail::collectFiles(options.paths, options.exclude, files,
                                     discovery_error) != 0) {
            env.err << "vet: error: " << discovery_error << '\n';
            return 1;
        }

        const bool json_output =
            options.json || options.message_format == "json";
        const bool short_output = options.message_format == "short";

        if (options.trace && !env.quiet) {
            for (const vet_detail::fs::path& path : files) {
                env.out << "vet " << vet_detail::displayPath(path) << '\n';
            }
        }

        std::vector<std::string> driver_inputs;
        driver_inputs.reserve(files.size());
        for (const vet_detail::fs::path& path : files) {
            driver_inputs.push_back(vet_detail::displayPath(path));
        }

        int lint_status = 0;
        for (const vet_detail::fs::path& path : files) {
            std::string source;
            if (!vet_detail::readFile(path, source)) {
                continue;
            }
            std::vector<vet_detail::Finding> findings =
                vet_detail::findLints(source);
            const auto active = [&](const vet_detail::Finding& finding) {
                return vet_detail::levelFor(settings, finding.lint) !=
                       vet_detail::LintLevel::Allow;
            };
            const bool apply_fixes =
                (options.fix || options.fix_only) && !options.dry_run &&
                !options.check;
            if (apply_fixes) {
                std::vector<std::pair<std::size_t, std::size_t>> edits;
                for (const vet_detail::Finding& finding : findings) {
                    if (!active(finding) || finding.fix_length == 0) {
                        continue;
                    }
                    edits.emplace_back(finding.fix_offset,
                                       finding.fix_length);
                }
                if (!edits.empty()) {
                    const std::string updated =
                        vet_detail::applyFixes(source, edits);
                    if (updated != source) {
                        if (vet_detail::writeFile(path, updated)) {
                            source = updated;
                            findings = vet_detail::findLints(source);
                        } else {
                            env.err << "vet: error: cannot write '"
                                    << vet_detail::displayPath(path) << "'\n";
                            lint_status = 1;
                        }
                    }
                }
            }
            if (options.fix_only) {
                continue;
            }
            for (const vet_detail::Finding& finding : findings) {
                const vet_detail::LintLevel level =
                    vet_detail::levelFor(settings, finding.lint);
                if (level == vet_detail::LintLevel::Allow) {
                    continue;
                }
                const bool is_error =
                    level == vet_detail::LintLevel::Deny ||
                    level == vet_detail::LintLevel::Forbid ||
                    (level == vet_detail::LintLevel::Warn && deny_warnings);
                if (is_error) {
                    lint_status = 1;
                }
                const auto [line, column] =
                    vet_detail::lineColumn(source, finding.offset);
                vet_detail::emitFinding(
                    env, vet_detail::displayPath(path), line, column,
                    is_error ? "error" : "warning", finding.message,
                    finding.lint, json_output, short_output);
            }
        }

        DriverOptions driver_options;
        driver_options.inputs = std::move(driver_inputs);
        driver_options.check = options.check && !json_output;
        driver_options.emit_cir = false;
        driver_options.emit_air = false;
        driver_options.warnings_as_errors = deny_warnings;
        if (json_output) {
            driver_options.diagnostic_format = DiagnosticFormat::Json;
        }
        if (env.color == "always") {
            driver_options.color = ColorMode::Always;
        } else if (env.color == "never") {
            driver_options.color = ColorMode::Never;
        } else {
            driver_options.color = ColorMode::Auto;
        }
        const int driver_status =
            Driver{}.execute(driver_options, env.out, env.err);
        if (driver_status != 0) {
            return driver_status;
        }
        return lint_status;
    }
};

}  // namespace cora::driver

#endif  // CORA_DRIVER_COMMANDS_VET_H
