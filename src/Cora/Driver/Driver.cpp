/**
 * @file Driver.cpp
 * @brief Implements option parsing, the JSON/text error printer, the
 *        single-file pipeline, and the scheduled multi-file parallel run.
 *
 * The parallel path uses the legacy `Unit` state machine: parse jobs discover
 * imports and submit more parse jobs, then lowering jobs are created in
 * dependency order and wait on their imports. Output ordering is fixed by the
 * root list so parallel execution does not reorder diagnostics or CIR.
 */

#include <Cora/AST/AST.h>
#include <Cora/CIR/Lowering.h>
#include <Cora/CIR/Printer.h>
#include <Cora/CIR/Verifier.h>
#include <Cora/Driver/Driver.h>
#include <Cora/Driver/JobScheduler.h>
#include <Cora/Driver/Unit.h>
#include <Cora/Lexer/Lexer.h>
#include <Cora/Parser/Parser.h>
#include <Cora/Support/InternPool.h>
#include <Cora/Support/SourceManager.h>

#include <cstdint>
#include <fstream>
#include <functional>
#include <iterator>
#include <mutex>
#include <ostream>
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace cora::driver
{
    namespace
    {
        /**
         * @brief Outcome of matching one command-line option.
         */
        enum class MatchResult : std::uint8_t
        {
            NoMatch,     ///< The argument names a different option.
            Matched,     ///< The option matched and `value` was filled.
            MissingValue, ///< The option matched but its value is absent.
        };

        /**
         * @brief Returns true when `text` begins with `prefix`.
         *
         * @param[in] text Text to inspect.
         * @param[in] prefix Prefix to match.
         * @return True on a prefix match.
         */
        [[nodiscard]] bool starts_with(std::string_view text,
                                       std::string_view prefix) noexcept
        {
            return text.size() >= prefix.size() &&
                   text.substr(0, prefix.size()) == prefix;
        }

        /**
         * @brief Matches `name` / `short_name` with a following or inline value.
         *
         * Supports `--name value`, `--name=value`, `-n value`, and `-nVALUE`.
         * On `Matched`, `value` references either `argv` storage or the inline
         * suffix of the current argument; `index` advances past a consumed
         * following argument.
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
        [[nodiscard]] MatchResult match_option(int argc, char **argv, int &index,
                                               std::string_view arg,
                                               std::string_view name,
                                               std::string_view short_name,
                                               std::string_view &value)
        {
            if (!short_name.empty() && arg.size() > short_name.size() &&
                starts_with(arg, short_name) && arg[short_name.size()] != '-')
            {
                value = arg.substr(short_name.size());
                return MatchResult::Matched;
            }
            if (arg.size() > name.size() && starts_with(arg, name) &&
                arg[name.size()] == '=')
            {
                value = arg.substr(name.size() + 1);
                return MatchResult::Matched;
            }
            if (arg == name || (!short_name.empty() && arg == short_name))
            {
                if (index + 1 >= argc || argv[index + 1] == nullptr)
                {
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
         * @return False for empty input, non-digits, overflow, or values above
         *         4096.
         */
        [[nodiscard]] bool parse_size(std::string_view text,
                                      std::size_t &value) noexcept
        {
            if (text.empty())
            {
                return false;
            }
            std::size_t result = 0;
            for (const char ch : text)
            {
                if (ch < '0' || ch > '9')
                {
                    return false;
                }
                result = result * 10 + static_cast<std::size_t>(ch - '0');
                if (result > 4096)
                {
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
        [[nodiscard]] std::string json_escape(std::string_view text)
        {
            std::string escaped;
            escaped.reserve(text.size() + 8);
            for (const char ch : text)
            {
                switch (ch)
                {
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
        void emit_error(std::ostream &err, const DriverOptions &options,
                        std::string_view file, std::string_view message)
        {
            if (options.diagnostic_format == DiagnosticFormat::Json)
            {
                err << "{\"file\":\"" << json_escape(file)
                    << "\",\"severity\":\"error\",\"message\":\""
                    << json_escape(message) << "\"}\n";
                return;
            }
            if (options.color == ColorMode::Always)
            {
                err << "\x1b[1;31merror:\x1b[0m ";
            }
            if (!file.empty())
            {
                err << file << ": ";
            }
            err << message;
            if (message.empty() || message.back() != '\n')
            {
                err << '\n';
            }
        }

        /**
         * @brief Returns the display path of a unit file.
         *
         * @param[in] state File state.
         * @return Copy of the stored path.
         */
        [[nodiscard]] std::string path_of(const FileState &state)
        {
            return state.path;
        }

        /**
         * @brief Parses and lowers one file without scheduling.
         *
         * @param[in] path Source path.
         * @param[in,out] out Stream receiving the CIR dump.
         * @param[in,out] err Stream receiving read/parse errors.
         * @return Process exit code.
         */
        int run_single_file(const std::string &path, std::ostream &out,
                            std::ostream &err)
        {
            std::ifstream input(path, std::ios::binary);
            if (!input)
            {
                err << "cannot open source file: " << path << '\n';
                return 1;
            }
            const std::string source{std::istreambuf_iterator<char>(input),
                                     std::istreambuf_iterator<char>()};
            if (input.bad())
            {
                err << "failed to read source file: " << path << '\n';
                return 1;
            }

            ast::AST ast;
            cir::CIR cir;
            std::string error;
            if (!Driver::lower_source(source, ast, cir, error, path))
            {
                err << error;
                if (error.empty() || error.back() != '\n')
                {
                    err << '\n';
                }
                return 1;
            }
            out << "; Lowered " << path << " to " << cir.size()
                << " CIR instructions.\n";
            cir::Printer::print(cir, out);
            return 0;
        }

        /**
         * @brief Runs the two-phase parse/lower schedule over all inputs.
         *
         * Parse jobs are deduplicated by file ID; lowering jobs are ordered by
         * the unit's topological order and depend on their imports' jobs.
         *
         * @param[in] options Parsed CLI configuration.
         * @param[in,out] out Normal-output stream.
         * @param[in,out] err Diagnostic stream.
         * @return Process exit code.
         */
        int run_parallel(const DriverOptions &options, std::ostream &out,
                         std::ostream &err)
        {
            auto sources = std::make_shared<core::SourceManager>();
            auto pool = std::make_shared<support::InternPool>();
            Unit unit(sources, pool);

            std::vector<core::FileID> roots;
            roots.reserve(options.inputs.size());
            bool load_failed = false;
            for (const std::string &path : options.inputs)
            {
                const core::FileID id = unit.add_file(path, true);
                if (id == core::INVALID_FILE_ID)
                {
                    emit_error(err, options, path, "cannot open source file");
                    load_failed = true;
                    continue;
                }
                roots.push_back(id);
            }
            if (load_failed)
            {
                return 1;
            }

            JobScheduler scheduler(options.jobs);

            // Phase 1: lex/parse every reachable file. Parse jobs discover
            // imports and dynamically enqueue parse jobs for them.
            std::mutex scheduled_mutex;
            std::unordered_set<core::FileID> scheduled;
            std::function<void(core::FileID)> schedule_parse;
            schedule_parse = [&](core::FileID id)
            {
                {
                    std::lock_guard<std::mutex> lock(scheduled_mutex);
                    if (!scheduled.insert(id).second)
                    {
                        return;
                    }
                }
                (void)scheduler.submit(
                    "parse:" + std::to_string(id),
                    [&unit, &schedule_parse, id]
                    {
                        std::string parse_error;
                        if (!unit.parse_file(id, parse_error))
                        {
                            return;
                        }
                        std::string import_error;
                        const std::vector<core::FileID> imports =
                            unit.resolve_imports(id, import_error);
                        for (const core::FileID dependency : imports)
                        {
                            schedule_parse(dependency);
                        }
                    });
            };
            for (const core::FileID id : roots)
            {
                schedule_parse(id);
            }
            scheduler.wait();

            std::vector<core::FileID> cycle;
            if (unit.has_cycle(&cycle))
            {
                std::ostringstream message;
                message << "import cycle detected:";
                for (std::size_t index = 0; index < cycle.size(); ++index)
                {
                    const FileState *state = unit.get(cycle[index]);
                    message << (index == 0 ? " " : " -> ")
                            << (state == nullptr ? std::string("<unknown>")
                                                 : path_of(*state));
                }
                emit_error(err, options, {}, message.str());
                return 1;
            }

            // Phase 2: lower and verify in dependency order. Each unit's
            // lowering job waits for the lowering jobs of its imports.
            const std::vector<core::FileID> order =
                unit.topological_order(roots);
            std::unordered_map<core::FileID, JobHandle> lower_jobs;
            for (const core::FileID id : order)
            {
                std::vector<JobHandle> dependencies;
                const FileState *state = unit.get(id);
                if (state != nullptr)
                {
                    for (const core::FileID dependency : state->imports)
                    {
                        const auto found = lower_jobs.find(dependency);
                        if (found != lower_jobs.end())
                        {
                            dependencies.push_back(found->second);
                        }
                    }
                }
                const JobHandle handle = scheduler.submit(
                    "lower:" + std::to_string(id),
                    [&unit, id]
                    {
                        std::string error;
                        (void)unit.lower_file(id, error);
                    },
                    std::move(dependencies));
                lower_jobs.emplace(id, handle);
            }
            scheduler.wait();

            bool failed = false;
            for (const core::FileID id : unit.files())
            {
                FileState *state = unit.get(id);
                if (state == nullptr)
                {
                    continue;
                }
                std::string message;
                {
                    std::lock_guard<std::mutex> lock(state->mutex);
                    if (state->status == UnitStatus::Failed)
                    {
                        message = state->error;
                    }
                }
                if (message.empty())
                {
                    continue;
                }
                failed = true;
                emit_error(err, options, path_of(*state), message);
            }
            if (failed)
            {
                return 1;
            }

            std::ostringstream output;
            if (options.check)
            {
                for (const core::FileID id : roots)
                {
                    const FileState *state = unit.get(id);
                    if (state != nullptr && state->status == UnitStatus::Verified)
                    {
                        output << path_of(*state) << ": ok\n";
                    }
                }
            }
            else if (options.emit_cir)
            {
                for (const core::FileID id : roots)
                {
                    const FileState *state = unit.get(id);
                    if (state == nullptr || !state->has_cir())
                    {
                        continue;
                    }
                    output << "; Lowered " << path_of(*state) << " to "
                           << state->cir.size() << " CIR instructions.\n";
                    cir::Printer::print(state->cir, output);
                }
            }

            if (!options.output.empty() && options.output != "-")
            {
                std::ofstream file(options.output, std::ios::binary);
                if (!file)
                {
                    emit_error(err, options, options.output,
                               "cannot open output file");
                    return 1;
                }
                file << output.str();
                if (!file)
                {
                    emit_error(err, options, options.output,
                               "failed to write output file");
                    return 1;
                }
            }
            else
            {
                out << output.str();
            }
            return 0;
        }
    } // namespace

    bool parse_driver_options(int argc, char **argv, DriverOptions &options,
                              std::string &error)
    {
        options = DriverOptions{};
        error.clear();
        if (argc <= 1)
        {
            return true;
        }
        if (argv == nullptr)
        {
            error = "invalid argument vector";
            return false;
        }

        bool end_of_options = false;
        for (int index = 1; index < argc; ++index)
        {
            if (argv[index] == nullptr)
            {
                error = "invalid argument vector";
                return false;
            }
            const std::string_view arg = argv[index];
            if (end_of_options || arg.empty() || arg == "-" || arg.front() != '-')
            {
                options.inputs.emplace_back(arg);
                continue;
            }
            if (arg == "--")
            {
                end_of_options = true;
                continue;
            }
            if (arg == "-h" || arg == "--help")
            {
                options.show_help = true;
                continue;
            }
            if (arg == "--version")
            {
                options.show_version = true;
                continue;
            }
            if (arg == "--emit-cir")
            {
                options.emit_cir = true;
                continue;
            }
            if (arg == "--check")
            {
                options.check = true;
                options.emit_cir = false;
                continue;
            }
            if (arg == "--Werror" || arg == "-Werror")
            {
                options.warnings_as_errors = true;
                continue;
            }
            if (arg == "--color")
            {
                options.color = ColorMode::Always;
                continue;
            }
            if (starts_with(arg, "--color="))
            {
                const std::string_view value = arg.substr(8);
                if (value == "always")
                {
                    options.color = ColorMode::Always;
                }
                else if (value == "never")
                {
                    options.color = ColorMode::Never;
                }
                else if (value == "auto")
                {
                    options.color = ColorMode::Auto;
                }
                else
                {
                    error = "invalid color mode '" + std::string(value) + "'";
                    return false;
                }
                continue;
            }

            std::string_view value;
            const MatchResult jobs = match_option(argc, argv, index, arg,
                                                  "--jobs", "-j", value);
            if (jobs == MatchResult::MissingValue)
            {
                error = "missing value for --jobs";
                return false;
            }
            if (jobs == MatchResult::Matched)
            {
                if (!parse_size(value, options.jobs))
                {
                    error = "invalid job count '" + std::string(value) + "'";
                    return false;
                }
                continue;
            }

            const MatchResult output = match_option(argc, argv, index, arg,
                                                    "--output", "-o", value);
            if (output == MatchResult::MissingValue)
            {
                error = "missing value for --output";
                return false;
            }
            if (output == MatchResult::Matched)
            {
                if (value.empty())
                {
                    error = "empty output path";
                    return false;
                }
                options.output = std::string(value);
                continue;
            }

            const MatchResult format = match_option(
                argc, argv, index, arg, "--diagnostic-format", "", value);
            if (format == MatchResult::MissingValue)
            {
                error = "missing value for --diagnostic-format";
                return false;
            }
            if (format == MatchResult::Matched)
            {
                if (value == "text")
                {
                    options.diagnostic_format = DiagnosticFormat::Text;
                }
                else if (value == "json")
                {
                    options.diagnostic_format = DiagnosticFormat::Json;
                }
                else
                {
                    error = "invalid diagnostic format '" + std::string(value) +
                            "'";
                    return false;
                }
                continue;
            }

            error = "unknown option '" + std::string(arg) + "'";
            return false;
        }
        return true;
    }

    std::string driver_usage()
    {
        return
            "usage: cora [options] <source.cora>...\n"
            "\n"
            "options:\n"
            "  -h, --help                     show this help message\n"
            "      --version                  print the compiler version\n"
            "  -j, --jobs <n>                 parallel compilation jobs "
            "(0 = auto)\n"
            "      --emit-cir                 print lowered CIR (default)\n"
            "      --check                    parse, lower, and verify without "
            "printing CIR\n"
            "  -o, --output <file>            write CIR output to <file> "
            "('-' = stdout)\n"
            "      --Werror                   treat warnings as errors\n"
            "      --color[=auto|always|never]\n"
            "      --diagnostic-format <text|json>\n";
    }

    std::string driver_version()
    {
        return "cora 0.1.0";
    }

    bool Driver::lower_source(std::string_view source, ast::AST &ast,
                              cir::CIR &cir, std::string &error,
                              std::string_view source_name)
    {
        error.clear();
        ast.clear();
        ast.source.assign(source);
        ast.tokens = lexer::Lexer(ast.source).lex();
        parser::Parser parser(ast);
        (void)parser.parse();

        if (ast.hasErrors())
        {
            std::ostringstream message;
            for (const ast::ParseError &parse_error : ast.errors)
            {
                message << parse_error.message << " at byte "
                        << parse_error.span.start_offset << '\n';
            }
            error = message.str();
            return false;
        }

        try
        {
            cir::Lowerer(ast, cir).lower();
            if (!source_name.empty())
            {
                cir.set_source_file(1, source_name);
            }
        }
        catch (const cir::LoweringError &lowering_error)
        {
            error = lowering_error.what();
            return false;
        }

        if (!cir::Verifier::verify(cir, error))
        {
            return false;
        }
        return true;
    }

    int Driver::run(int argc, char **argv, std::ostream &out,
                    std::ostream &err) const
    {
        DriverOptions options;
        std::string error;
        if (!parse_driver_options(argc, argv, options, error))
        {
            emit_error(err, options, {}, error);
            err << driver_usage();
            return 2;
        }
        if (options.show_help)
        {
            out << driver_usage();
            return 0;
        }
        if (options.show_version)
        {
            out << driver_version() << '\n';
            return 0;
        }
        if (options.inputs.empty())
        {
            emit_error(err, options, {}, "no input files");
            err << driver_usage();
            return 2;
        }

        // Keep the original single-file presentation (and its exact output)
        // for the common case.
        if (options.inputs.size() == 1 && options.output.empty() &&
            !options.check && options.emit_cir)
        {
            return run_single_file(options.inputs.front(), out, err);
        }
        return run_parallel(options, out, err);
    }

} // namespace cora::driver
