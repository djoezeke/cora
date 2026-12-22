/**
 * @file Driver.cpp
 * @brief Implements option parsing, the text/JSON error printer, the
 *        single-buffer pipeline, the root compiler front controller, and the
 *        parallel multi-file run.
 */

#include <Cora/AIR/Printer.h>
#include <Cora/AIR/Verifier.h>
#include <Cora/AST/AST.h>
#include <Cora/AstGen/AstGen.h>
#include <Cora/CIR/CIR.h>
#include <Cora/CIR/Printer.h>
#include <Cora/Driver/Commands/Fmt.h>
#include <Cora/Driver/Commands/Run.h>
#include <Cora/Driver/Commands/Vet.h>
#include <Cora/Driver/Compilation.h>
#include <Cora/Driver/Driver.h>
#include <Cora/Parser/Parser.h>
#include <Cora/Sema/Sema.h>
#include <Cora/Support/InternPool.h>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <ostream>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace cora::driver {
namespace {
/**
 * @brief Outcome of matching one command-line option.
 */
enum class MatchResult : std::uint8_t {
    NoMatch,       ///< The argument names a different option.
    Matched,       ///< The option matched and `value` was filled.
    MissingValue,  ///< The option matched but its value is absent.
};

/**
 * @brief Returns true when `text` begins with `prefix`.
 *
 * @param[in] text Text to inspect.
 * @param[in] prefix Prefix to match.
 * @return True on a prefix match.
 */
[[nodiscard]] bool starts_with(std::string_view text,
                               std::string_view prefix) noexcept {
    return text.size() >= prefix.size() &&
           text.substr(0, prefix.size()) == prefix;
}

/**
 * @brief Matches `name` / `short_name` with a following or inline value.
 *
 * Supports `--name value`, `--name=value`, `-n value`, and `-nVALUE`.
 *
 * @param[in] argc Argument count.
 * @param[in] argv Argument vector.
 * @param[in,out] index Index of the current argument.
 * @param[in] arg Current argument text.
 * @param[in] name Long option spelling including `--`.
 * @param[in] short_name Short spelling including `-`, or empty.
 * @param[out] value Option value on `Matched`.
 * @return Match outcome.
 */
[[nodiscard]] MatchResult match_option(int argc, char** argv, int& index,
                                       std::string_view arg,
                                       std::string_view name,
                                       std::string_view short_name,
                                       std::string_view& value) {
    if (!short_name.empty() && arg.size() > short_name.size() &&
        starts_with(arg, short_name) && arg[short_name.size()] != '-') {
        value = arg.substr(short_name.size());
        return MatchResult::Matched;
    }
    if (arg.size() > name.size() && starts_with(arg, name) &&
        arg[name.size()] == '=') {
        value = arg.substr(name.size() + 1);
        return MatchResult::Matched;
    }
    if (arg == name || (!short_name.empty() && arg == short_name)) {
        if (index + 1 >= argc || argv[index + 1] == nullptr) {
            return MatchResult::MissingValue;
        }
        value = argv[++index];
        return MatchResult::Matched;
    }
    return MatchResult::NoMatch;
}

/**
 * @brief Parses a small non-negative job count.
 *
 * @param[in] text Decimal digits.
 * @param[out] value Parsed value on success.
 * @return False for empty input, non-digits, or overflow above 4096.
 */
[[nodiscard]] bool parse_size(std::string_view text,
                              std::size_t& value) noexcept {
    if (text.empty()) {
        return false;
    }
    std::size_t result = 0;
    for (const char ch : text) {
        if (ch < '0' || ch > '9') {
            return false;
        }
        result = result * 10 + static_cast<std::size_t>(ch - '0');
        if (result > 4096) {
            return false;
        }
    }
    value = result;
    return true;
}

/**
 * @brief Escapes `"`, `\`, and control characters for JSON output.
 *
 * @param[in] text Raw text.
 * @return Escaped text without surrounding quotes.
 */
[[nodiscard]] std::string json_escape(std::string_view text) {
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

/**
 * @brief Writes one error in the selected diagnostic format.
 *
 * @param[in,out] err Error stream.
 * @param[in] options Formatting options.
 * @param[in] file Source path; omitted from text output when empty.
 * @param[in] message Error text.
 */
void emit_error(std::ostream& err, const DriverOptions& options,
                std::string_view file, std::string_view message) {
    if (options.diagnostic_format == DiagnosticFormat::Json) {
        err << "{\"file\":\"" << json_escape(file)
            << "\",\"severity\":\"error\",\"message\":\""
            << json_escape(message) << "\"}\n";
        return;
    }
    if (options.color == ColorMode::Always) {
        err << "\x1b[1;31merror:\x1b[0m ";
    }
    if (!file.empty()) {
        err << file << ": ";
    }
    err << message;
    if (message.empty() || message.back() != '\n') {
        err << '\n';
    }
}

/// @brief Returns true for the values accepted by --color.
[[nodiscard]] bool is_color_choice(std::string_view word) noexcept {
    return word == "auto" || word == "always" || word == "never";
}

/// @brief Returns true for a source path rather than a subcommand word.
[[nodiscard]] bool looks_like_source(std::string_view word,
                                     const std::string& directory) {
    if (word.size() >= 5 && word.substr(word.size() - 5) == ".cora") {
        return true;
    }
    if (word.find_first_of("/\\") != std::string_view::npos) {
        return true;
    }
    std::error_code error;
    const std::filesystem::path path{std::string(word)};
    return std::filesystem::exists(
        directory.empty() ? path : std::filesystem::path(directory) / path,
        error);
}

/// @brief Declares Cora's global options on a parser or argument group.
template <typename Target>
void declareGlobalFlags(GlobalFlags& flags, Target& target) {
    target.add_argument("-v", "--verbose")
        .action("count")
        .bind(flags.verbose)
        .help("Use verbose output (-vv very verbose)");
    target.add_argument("-q", "--quiet")
        .action("store_true")
        .bind(flags.quiet)
        .help("Do not print log messages");
    target.add_argument("--color")
        .metavar("WHEN")
        .choices({"auto", "always", "never"})
        .bind(flags.color)
        .help("Coloring: auto, always, never");
    target.add_argument("-C", "--directory")
        .metavar("DIR")
        .bind(flags.directory)
        .help("Run as if started in DIR");
}

/// @brief Root compiler options parsed with the modern argparse API.
struct RootOptions {
    std::vector<std::string> inputs;
    std::string output;
    std::string jobs = "0";
    bool emit_cir = false;
    bool emit_air = false;
    bool check = false;
    bool werror = false;
    std::string color = "auto";
    std::string diagnostic_format = "text";
    int verbose = 0;
    bool quiet = false;
    std::string directory;
};

/// @brief Normalizes legacy spellings before parsing root compiler options.
[[nodiscard]] std::vector<std::string> normalize_root_tokens(
    int argc, const char* const* argv) {
    std::vector<std::string> tokens;
    if (argc <= 1 || argv == nullptr) {
        return tokens;
    }
    bool options_ended = false;
    for (int index = 1; index < argc; ++index) {
        std::string token = argv[index] != nullptr ? argv[index] : "";
        if (options_ended) {
            tokens.push_back(std::move(token));
            continue;
        }
        if (token == "--") {
            options_ended = true;
            tokens.push_back(std::move(token));
            continue;
        }
        if (token == "-Werror") {
            tokens.emplace_back("--Werror");
            continue;
        }
        if (token == "--emit--air") {
            tokens.emplace_back("--emit-air");
            continue;
        }
        if (token == "--emit--cir") {
            tokens.emplace_back("--emit-cir");
            continue;
        }
        if (token == "--color") {
            const bool has_next = index + 1 < argc && argv[index + 1] != nullptr;
            if (has_next && is_color_choice(argv[index + 1])) {
                tokens.push_back(token);
                tokens.emplace_back(argv[++index]);
            } else {
                tokens.emplace_back("--color=always");
            }
            continue;
        }
        tokens.push_back(std::move(token));
    }
    return tokens;
}

/// @brief Returns true when a root invocation asks for help or version.
[[nodiscard]] bool root_requests_help(
    const std::vector<std::string>& tokens) noexcept {
    for (const std::string& token : tokens) {
        if (token == "--") {
            break;
        }
        if (token == "-h" || token == "--help") {
            return true;
        }
    }
    return false;
}

[[nodiscard]] bool root_requests_version(
    const std::vector<std::string>& tokens) noexcept {
    for (const std::string& token : tokens) {
        if (token == "--") {
            break;
        }
        if (token == "-V" || token == "--version") {
            return true;
        }
    }
    return false;
}

/// @brief Combined compile + subcommand help for the root command.
[[nodiscard]] std::string root_help_text() {
    std::string text = driver_usage();
    text += "\nCommands:\n"
            "  run      Build and run the current package\n"
            "  fmt      Format the source files\n"
            "  vet      Analyze source files for problems\n"
            "  help     Print help for a command\n";
    return text;
}

/// @brief Temporarily changes the process working directory for `-C`.
class DirectoryGuard {
   public:
    DirectoryGuard() = default;
    DirectoryGuard(const DirectoryGuard&) = delete;
    DirectoryGuard& operator=(const DirectoryGuard&) = delete;
    ~DirectoryGuard() {
        if (m_Active) {
            std::error_code error;
            std::filesystem::current_path(m_Saved, error);
        }
    }

    [[nodiscard]] bool enter(const std::string& directory,
                             std::ostream& err) {
        if (directory.empty()) {
            return true;
        }
        std::error_code error;
        m_Saved = std::filesystem::current_path(error);
        if (error) {
            err << "error: cannot determine current directory: "
                << error.message() << '\n';
            return false;
        }
        std::filesystem::current_path(directory, error);
        if (error) {
            err << "error: cannot change directory to '" << directory
                << "': " << error.message() << '\n';
            return false;
        }
        m_Active = true;
        return true;
    }

   private:
    std::filesystem::path m_Saved;
    bool m_Active = false;
};

/// @brief Extracts `-C/--directory` from a subcommand invocation.
[[nodiscard]] std::string find_directory_option(
    int argc, const char* const* argv) {
    if (argc < 2 || argv == nullptr) {
        return {};
    }
    for (int index = 1; index < argc; ++index) {
        const std::string_view token =
            argv[index] != nullptr ? argv[index] : "";
        if (token == "--") {
            break;
        }
        if (token == "-C" || token == "--directory") {
            return index + 1 < argc && argv[index + 1] != nullptr
                       ? std::string(argv[index + 1])
                       : std::string();
        }
        if (starts_with(token, "--directory=")) {
            return std::string(token.substr(12));
        }
        if (token.size() > 2 && starts_with(token, "-C")) {
            return std::string(token.substr(2));
        }
    }
    return {};
}

using Root = Registry<Run, Fmt, Vet>;

constexpr AppInfo kAppInfo{"cora", "0.1.0", "The Cora compiler and tools."};

[[nodiscard]] bool is_known_command(std::string_view word) noexcept {
    return word == "help" || Root::find(word) != npos;
}

enum class Route : std::uint8_t {
    RootCompile,
    Subcommand,
    RootHelp,
    RootVersion,
    RootList,
};

[[nodiscard]] bool is_verbose_flag(std::string_view token) noexcept {
    return token.size() >= 2 && token[0] == '-' &&
           token.find_first_not_of('v', 1) == std::string_view::npos;
}

/// @brief Decides whether argv is a subcommand or the root compiler.
[[nodiscard]] Route classify_invocation(int argc, const char* const* argv) {
    if (argc < 2 || argv == nullptr) {
        return Route::RootCompile;
    }
    bool want_help = false;
    bool want_version = false;
    bool want_list = false;
    std::string directory;
    for (int index = 1; index < argc; ++index) {
        const std::string_view token =
            argv[index] != nullptr ? argv[index] : "";
        if (token == "--") {
            return Route::RootCompile;
        }
        if (token == "-h" || token == "--help") {
            want_help = true;
            continue;
        }
        if (token == "-V" || token == "--version") {
            want_version = true;
            continue;
        }
        if (token == "--list") {
            want_list = true;
            continue;
        }
        if (is_verbose_flag(token) || token == "--verbose" || token == "-q" ||
            token == "--quiet") {
            continue;
        }
        if (token == "-C" || token == "--directory") {
            if (index + 1 >= argc || argv[index + 1] == nullptr) {
                return Route::RootCompile;
            }
            directory = argv[++index];
            continue;
        }
        if (starts_with(token, "--directory=")) {
            directory = std::string(token.substr(12));
            continue;
        }
        if (token.size() > 2 && starts_with(token, "-C")) {
            directory = std::string(token.substr(2));
            continue;
        }
        if (starts_with(token, "--color=")) {
            continue;
        }
        if (token == "--color") {
            const bool has_next = index + 1 < argc && argv[index + 1] != nullptr;
            if (has_next && is_color_choice(argv[index + 1])) {
                ++index;
                continue;
            }
            if (has_next && is_known_command(argv[index + 1])) {
                continue;
            }
            return Route::RootCompile;
        }
        if (is_known_command(token)) {
            return Route::Subcommand;
        }
        if (!token.empty() && token[0] == '-') {
            return Route::RootCompile;
        }
        if (looks_like_source(token, directory)) {
            return Route::RootCompile;
        }
        return Route::Subcommand;
    }
    if (want_help) {
        return Route::RootHelp;
    }
    if (want_version) {
        return Route::RootVersion;
    }
    if (want_list) {
        return Route::RootList;
    }
    return Route::RootCompile;
}

/// @brief Parses and executes the root `cora [options] sources...` command.
[[nodiscard]] int run_root_compile(int argc, const char* const* argv,
                                   std::ostream& out, std::ostream& err) {
    const std::vector<std::string> tokens = normalize_root_tokens(argc, argv);
    if (root_requests_help(tokens)) {
        out << root_help_text();
        return 0;
    }
    if (root_requests_version(tokens)) {
        out << driver_version() << '\n';
        return 0;
    }

    argparse::Typed<RootOptions> cli("cora", "The Cora compiler and tools.");
    cli.add(&RootOptions::inputs, "inputs")
        .nargs('*')
        .help("Source files");
    cli.add(&RootOptions::output, "-o", "--output")
        .metavar("FILE")
        .help("Write output to FILE ('-' means stdout)");
    cli.add(&RootOptions::jobs, "-j", "--jobs")
        .metavar("N")
        .default_value("0")
        .help("Worker count (0 = hardware, 1 = serial)");
    cli.add(&RootOptions::emit_cir, "--emit-cir")
        .action("store_true")
        .help("Print lowered CIR");
    cli.add(&RootOptions::emit_air, "--emit-air")
        .action("store_true")
        .help("Analyze and print AIR");
    cli.add(&RootOptions::check, "--check")
        .action("store_true")
        .help("Parse and analyze without printing output");
    cli.add(&RootOptions::werror, "--Werror")
        .action("store_true")
        .help("Treat warnings as errors");
    cli.add(&RootOptions::color, "--color")
        .metavar("WHEN")
        .nargs('?')
        .implicit_value("always")
        .default_value("auto")
        .help("Coloring: auto, always, never");
    cli.add(&RootOptions::diagnostic_format, "--diagnostic-format")
        .metavar("FORMAT")
        .default_value("text")
        .help("Diagnostic format (text or json)");
    cli.add(&RootOptions::verbose, "-v", "--verbose")
        .action("count")
        .help("Use verbose output (-vv very verbose)");
    cli.add(&RootOptions::quiet, "-q", "--quiet")
        .action("store_true")
        .help("Do not print log messages");
    cli.add(&RootOptions::directory, "-C", "--directory")
        .metavar("DIR")
        .help("Run as if started in DIR");

    const auto parsed = cli.try_parse(tokens);
    if (!parsed) {
        const argparse::ParseFailure failure = parsed.error();
        if (failure.code == argparse::ErrorCode::HelpRequested) {
            out << root_help_text();
            return 0;
        }
        if (failure.code == argparse::ErrorCode::VersionRequested) {
            out << driver_version() << '\n';
            return 0;
        }
        std::string message = failure.message;
        if (failure.code == argparse::ErrorCode::UnknownOption) {
            constexpr std::string_view prefix = "unrecognized argument: ";
            if (starts_with(message, prefix)) {
                message = "unknown option '" +
                          message.substr(prefix.size()) + "'";
            } else {
                message = "unknown option: " + message;
            }
        } else if (failure.code == argparse::ErrorCode::MissingValue) {
            message = "missing value: " + message;
        }
        DriverOptions diagnostic_options;
        emit_error(err, diagnostic_options, {}, message);
        err << driver_usage();
        return 2;
    }

    const RootOptions& parsed_options = *parsed;
    DriverOptions options;
    options.inputs = parsed_options.inputs;
    options.output = parsed_options.output;
    if (!parse_size(parsed_options.jobs, options.jobs)) {
        emit_error(err, options, {},
                   "invalid job count '" + parsed_options.jobs + "'");
        err << driver_usage();
        return 2;
    }
    if (parsed_options.color == "always") {
        options.color = ColorMode::Always;
    } else if (parsed_options.color == "never") {
        options.color = ColorMode::Never;
    } else if (parsed_options.color == "auto") {
        options.color = ColorMode::Auto;
    } else {
        emit_error(err, options, {},
                   "invalid color mode '" + parsed_options.color + "'");
        err << driver_usage();
        return 2;
    }
    if (parsed_options.diagnostic_format == "text") {
        options.diagnostic_format = DiagnosticFormat::Text;
    } else if (parsed_options.diagnostic_format == "json") {
        options.diagnostic_format = DiagnosticFormat::Json;
    } else {
        emit_error(err, options, {},
                   "invalid diagnostic format '" +
                       parsed_options.diagnostic_format + "'");
        err << driver_usage();
        return 2;
    }
    options.warnings_as_errors = parsed_options.werror;
    if (parsed_options.check) {
        options.check = true;
        options.emit_cir = false;
        options.emit_air = false;
    } else if (parsed_options.emit_cir || parsed_options.emit_air) {
        options.emit_cir = parsed_options.emit_cir;
        options.emit_air = parsed_options.emit_air;
    } else {
        options.emit_cir = true;
        options.emit_air = false;
    }

    DirectoryGuard directory;
    if (!directory.enter(parsed_options.directory, err)) {
        return 1;
    }
    return Driver{}.execute(options, out, err);
}

}  // namespace

bool parse_driver_options(int argc, char** argv, DriverOptions& options,
                          std::string& error) {
    options = DriverOptions{};
    error.clear();
    if (argc <= 1) {
        return true;
    }
    if (argv == nullptr) {
        error = "invalid argument vector";
        return false;
    }

    bool end_of_options = false;
    for (int index = 1; index < argc; ++index) {
        if (argv[index] == nullptr) {
            error = "invalid argument vector";
            return false;
        }
        const std::string_view arg = argv[index];
        if (end_of_options || arg.empty() || arg == "-" || arg.front() != '-') {
            options.inputs.emplace_back(arg);
            continue;
        }
        if (arg == "--") {
            end_of_options = true;
            continue;
        }
        if (arg == "-h" || arg == "--help") {
            options.show_help = true;
            continue;
        }
        if (arg == "--version") {
            options.show_version = true;
            continue;
        }
        if (arg == "--emit-cir") {
            options.emit_cir = true;
            options.emit_air = false;
            continue;
        }
        if (arg == "--emit-air" || arg == "--emit--air") {
            options.emit_air = true;
            options.emit_cir = false;
            continue;
        }
        if (arg == "--check") {
            options.check = true;
            options.emit_cir = false;
            options.emit_air = false;
            continue;
        }
        if (arg == "--Werror" || arg == "-Werror") {
            options.warnings_as_errors = true;
            continue;
        }
        if (arg == "--color") {
            options.color = ColorMode::Always;
            continue;
        }
        if (starts_with(arg, "--color=")) {
            const std::string_view value = arg.substr(8);
            if (value == "always") {
                options.color = ColorMode::Always;
            } else if (value == "never") {
                options.color = ColorMode::Never;
            } else if (value == "auto") {
                options.color = ColorMode::Auto;
            } else {
                error = "invalid color mode '" + std::string(value) + "'";
                return false;
            }
            continue;
        }

        std::string_view value;
        const MatchResult jobs =
            match_option(argc, argv, index, arg, "--jobs", "-j", value);
        if (jobs == MatchResult::MissingValue) {
            error = "missing value for --jobs";
            return false;
        }
        if (jobs == MatchResult::Matched) {
            if (!parse_size(value, options.jobs)) {
                error = "invalid job count '" + std::string(value) + "'";
                return false;
            }
            continue;
        }

        const MatchResult output =
            match_option(argc, argv, index, arg, "--output", "-o", value);
        if (output == MatchResult::MissingValue) {
            error = "missing value for --output";
            return false;
        }
        if (output == MatchResult::Matched) {
            if (value.empty()) {
                error = "empty output path";
                return false;
            }
            options.output = std::string(value);
            continue;
        }

        const MatchResult format = match_option(
            argc, argv, index, arg, "--diagnostic-format", "", value);
        if (format == MatchResult::MissingValue) {
            error = "missing value for --diagnostic-format";
            return false;
        }
        if (format == MatchResult::Matched) {
            if (value == "text") {
                options.diagnostic_format = DiagnosticFormat::Text;
            } else if (value == "json") {
                options.diagnostic_format = DiagnosticFormat::Json;
            } else {
                error =
                    "invalid diagnostic format '" + std::string(value) + "'";
                return false;
            }
            continue;
        }

        error = "unknown option '" + std::string(arg) + "'";
        return false;
    }
    return true;
}

std::string driver_usage() {
    return "usage: cora [options] <source.cora>...\n"
           "\n"
           "options:\n"
           "  -h, --help                     show this help message\n"
           "      --version                  print the compiler version\n"
           "  -j, --jobs <n>                 worker count (0 = hardware, "
           "1 = serial)\n"
           "      --emit-cir                 print lowered CIR (default)\n"
           "      --emit-air                 analyze and print AIR\n"
           "      --check                    parse and analyze without printing "
           "output\n"
           "  -o, --output <file>            write output to <file> "
           "('-' = stdout)\n"
           "      --Werror                   treat warnings as errors\n"
           "      --color[=auto|always|never]\n"
           "      --diagnostic-format <text|json>\n";
}

std::string driver_version() { return "cora 0.1.0"; }

bool Driver::lower_source(std::string_view source, ast::AST& ast,
                          cir::Module& module, std::string& error,
                          std::string_view source_name) {
    error.clear();
    ast.clear();

    parser::Parser parser(source);
    (void)parser.parse();
    ast = std::move(parser.ast());

    if (ast.hasErrors()) {
        std::ostringstream message;
        if (!source_name.empty()) {
            message << source_name << ": ";
        }
        message << ast.errors.size() << " parse error(s)\n";
        for (const ast::ParseError& parse_error : ast.errors) {
            message << "byte " << parse_error.span.start_offset << ": "
                    << parse_error.message << '\n';
        }
        error = message.str();
        return false;
    }

    AstGen generator(ast, module);
    generator.generate();
    return true;
}

void GlobalFlags::declare(argparse::ArgumentParser& parser) {
    declareGlobalFlags(*this, parser);
}

void GlobalFlags::declare(argparse::ArgumentParser::ArgumentGroup& group) {
    declareGlobalFlags(*this, group);
}

void GlobalFlags::merge(Env& env) { merge_into(env); }

void GlobalFlags::merge_into(Env& env) const {
    env.verbosity += verbose;
    env.quiet = env.quiet || quiet;
    if (!color.empty()) {
        env.color = color;
    }
    if (!directory.empty()) {
        env.directory = directory;
    }
}

Driver::Driver() noexcept : Application(kAppInfo, Root::view()) {}

std::unique_ptr<GlobalOptions> Driver::createGlobalOptions() const {
    return std::make_unique<GlobalFlags>();
}

std::vector<std::string> Driver::normalizeArguments(
    int argc, const char* const* argv) const {
    if (argc < 1 || argv == nullptr) {
        return {};
    }
    std::vector<std::string> out;
    out.emplace_back(argv[0] != nullptr ? argv[0] : "cora");
    bool vet_command = false;
    for (int index = 1; index < argc; ++index) {
        const std::string_view token =
            argv[index] != nullptr ? argv[index] : "";
        if (token == "--") {
            break;
        }
        if (token == "vet") {
            vet_command = true;
            break;
        }
        if (token == "-C" || token == "--directory" || token == "--color") {
            if (index + 1 < argc) {
                ++index;
            }
            continue;
        }
        if (!token.empty() && token.front() == '-') {
            continue;
        }
        break;
    }
    bool options_ended = false;
    for (int index = 1; index < argc; ++index) {
        std::string token = argv[index] != nullptr ? argv[index] : "";
        if (options_ended) {
            out.push_back(std::move(token));
            continue;
        }
        if (token == "--") {
            options_ended = true;
            out.push_back(std::move(token));
            continue;
        }
        if (token == "-Werror") {
            out.emplace_back("--Werror");
            continue;
        }
        if (vet_command) {
            // Go's flag package spells multi-letter flags with a single dash.
            // Accept those spellings for go vet compatibility while keeping
            // argparse's conventional double-dash option names.
            constexpr std::string_view go_flags[] = {
                "-json",        "-printf",   "-shadow",
                "-unreachable", "-structtag", "-copylocks",
                "-vettool",     "-fix",      "-tests",
            };
            bool rewritten = false;
            for (const std::string_view flag : go_flags) {
                if (token == flag) {
                    token.insert(token.begin(), '-');
                    rewritten = true;
                    break;
                }
                if (starts_with(token, flag) && token.size() > flag.size() &&
                    token[flag.size()] == '=') {
                    token.insert(token.begin(), '-');
                    rewritten = true;
                    break;
                }
            }
            if (rewritten) {
                out.push_back(std::move(token));
                continue;
            }
        }
        if (token == "--color") {
            const bool has_next = index + 1 < argc && argv[index + 1] != nullptr;
            if (has_next && is_color_choice(argv[index + 1])) {
                out.push_back(token);
                out.emplace_back(argv[++index]);
            } else {
                out.emplace_back("--color=always");
            }
            continue;
        }
        out.push_back(std::move(token));
    }
    return out;
}

int Driver::execute(const DriverOptions& options, std::ostream& out,
                    std::ostream& err) const {
    if (options.show_help) {
        out << driver_usage();
        return 0;
    }
    if (options.show_version) {
        out << driver_version() << '\n';
        return 0;
    }
    if (options.inputs.empty()) {
        emit_error(err, options, {}, "no input files");
        err << driver_usage();
        return 2;
    }

    std::ostringstream output;
    int status = 0;

    CompilationOptions compilation_options;
    compilation_options.jobs = options.jobs;
    Compilation compilation(std::move(compilation_options));
    for (const std::string& path : options.inputs) {
        (void)compilation.add_root_file(path);
    }

    const bool front_end_ok = compilation.compile();
    if (!front_end_ok) {
        status = 1;
    }
    for (const FrontEndDiagnostic& diagnostic :
         compilation.frontEndDiagnostics()) {
        status = 1;
        emit_error(err, options, diagnostic.path, diagnostic.message);
    }

    if (front_end_ok) {
        const sema::Result& analysis = compilation.analysis();
        const std::vector<Unit*>& units = compilation.orderedUnits();
        const std::string fallback_path =
            units.empty()
                ? (options.inputs.empty() ? std::string{}
                                          : options.inputs.front())
                : units.front()->path;
        bool semantic_error = false;
        for (const sema::Diagnostic& diagnostic : analysis.diagnostics) {
            const bool is_error =
                diagnostic.severity == sema::Severity::Error ||
                options.warnings_as_errors;
            if (!is_error) {
                continue;
            }
            semantic_error = true;
            status = 1;
            const std::string path =
                diagnostic.module < units.size()
                    ? units[diagnostic.module]->path
                    : fallback_path;
            std::ostringstream message;
            message << diagnostic.line << ':' << diagnostic.column << ": "
                    << diagnostic.message;
            emit_error(err, options, path, message.str());
        }

        bool verified = false;
        if (!semantic_error) {
            const std::vector<std::string> problems =
                air::Verifier::verify(analysis.module, compilation.pool());
            for (const std::string& problem : problems) {
                status = 1;
                emit_error(err, options, fallback_path,
                           "AIR verifier: " + problem);
            }
            verified = problems.empty();
        }

        if (status == 0 && verified) {
            if (options.check) {
                for (Unit* unit : units) {
                    if (unit->is_root) {
                        output << unit->path << ": ok\n";
                    }
                }
            } else {
                if (options.emit_cir) {
                    for (const Unit* unit : units) {
                        std::size_t instructions = 0;
                        for (const cir::Chunk& chunk : unit->cir.chunks) {
                            instructions += chunk.op.size();
                        }
                        output << "; Lowered " << unit->path << " to "
                               << instructions << " CIR instructions in "
                               << unit->cir.chunks.size() << " chunks.\n";
                        cir::Printer::print(unit->cir, output);
                    }
                }
                if (options.emit_air) {
                    output << "; Analyzed " << fallback_path << " to "
                           << analysis.module.functions.size()
                           << " AIR functions and "
                           << analysis.module.globals.size() << " globals.\n";
                    air::Printer::print(analysis.module, compilation.pool(),
                                        output);
                }
            }
        }
    }

    if (!options.output.empty() && options.output != "-") {
        std::ofstream file(options.output, std::ios::binary);
        if (!file) {
            emit_error(err, options, options.output, "cannot open output file");
            return 1;
        }
        file << output.str();
        if (!file) {
            emit_error(err, options, options.output,
                       "failed to write output file");
            return 1;
        }
    } else {
        out << output.str();
    }
    return status;
}

int Driver::run(int argc, char** argv, std::ostream& out,
                std::ostream& err) const {
    return run(argc, static_cast<const char* const*>(argv), out, err);
}

int Driver::run(int argc, const char* const* argv, std::ostream& out,
                std::ostream& err) const {
    switch (classify_invocation(argc, argv)) {
        case Route::RootHelp:
            out << root_help_text();
            return 0;
        case Route::RootVersion:
            out << driver_version() << '\n';
            return 0;
        case Route::RootList: {
            Env env(out, err);
            return Application::run(env, argc, argv);
        }
        case Route::Subcommand: {
            DirectoryGuard directory;
            if (!directory.enter(find_directory_option(argc, argv), err)) {
                return 1;
            }
            Env env(out, err);
            return Application::run(env, argc, argv);
        }
        case Route::RootCompile:
            break;
    }
    return run_root_compile(argc, argv, out, err);
}

}  // namespace cora::driver
