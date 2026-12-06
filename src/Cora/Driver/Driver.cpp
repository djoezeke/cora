#include <Cora/AIR/AIR.h>
#include <Cora/AIR/CFG.h>
#include <Cora/CIR/CIR.h>
#include <Cora/CIR/Reader.h>
#include <Cora/CIR/Writer.h>
#include <Cora/CodeGen/CBackend.h>
#include <Cora/CodeGen/LLVMBackend.h>
#include <Cora/Core/DiagnosticEmitter.h>
#include <Cora/Core/DiagnosticEngine.h>
#include <Cora/Driver/Driver.h>
#include <Cora/Driver/Manifest.h>
#include <Cora/Frontend/Lower.h>
#include <Cora/Lexer/Lexer.h>
#include <Cora/Lexer/TokenNames.h>
#include <Cora/Parser/Parser.h>
#include <Cora/Sema/BorrowChecker.h>
#include <Cora/Sema/NameResolver.h>
#include <Cora/Sema/SymbolTable.h>
#include <Cora/Support/ContentAddressedStorage.h>
#include <Cora/Support/ImportSyntax.h>
#include <Cora/Support/SHA256.h>
#include <Cora/Support/SourceManager.h>

#include <algorithm>
#include <argparse.h>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <deque>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <memory>
#include <mytoml/mytoml.hpp>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <process.h>
#include <windows.h>
#elif defined(__APPLE__)
#include <mach-o/dyld.h>
#else
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace cora::driver
{
    namespace
    {
        namespace fs = std::filesystem;

        enum class EmitKind
        {
            Check,
            Stats,
            C,
            LLVMIR,
            Header,
            Ast,
            Cir,
            Air,
            Tokens,
        };

        struct Options
        {
            bool check = false;
            bool verbose = false;
            bool version = false;
            bool emit_header = false;
            bool cache_enabled = true;
            std::vector<std::string> paths;
            std::vector<std::string> emits;
            std::optional<fs::path> output;
            std::optional<fs::path> out_dir;
            std::optional<fs::path> manifest;
            std::optional<fs::path> cache_dir;
        };

        struct ParsedFile
        {
            fs::path path;
            ast::AST ast;
        };

        struct Compilation
        {
            frontend::LowerResult lowered;
            air::AIRModule legacy_air;
            air::CfgModule cfg;
            std::string c_source;
            std::string c_header;
            std::string llvm_ir;
        };

        [[nodiscard]] fs::path normalize(const fs::path &path)
        {
            std::error_code code;
            fs::path absolute = fs::absolute(path, code);
            if (code)
                absolute = path;
            return absolute.lexically_normal();
        }

        [[nodiscard]] static fs::path executable_path(const char *argv0)
        {
#ifdef _WIN32
            constexpr std::size_t executable_path_buffer_size = 32768;
            std::vector<wchar_t> buffer(executable_path_buffer_size, L'\0');
            const DWORD length = GetModuleFileNameW(
                nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
            if (length > 0 && length < buffer.size())
            {
                return fs::path{
                    std::wstring(buffer.data(), length,
                                 std::allocator<wchar_t>{}),
                    fs::path::auto_format};
            }
#elif defined(__APPLE__)
            std::uint32_t size = 0;
            (void)_NSGetExecutablePath(nullptr, &size);
            if (size > 0)
            {
                std::vector<char> buffer(size, '\0');
                if (_NSGetExecutablePath(buffer.data(), &size) == 0)
                {
                    return normalize(fs::path(buffer.data()));
                }
            }
#else
            constexpr std::size_t executable_path_buffer_size = 4096;
            std::vector<char> buffer(executable_path_buffer_size, '\0');
            const ssize_t length =
                readlink("/proc/self/exe", buffer.data(), buffer.size() - 1);
            if (length > 0)
            {
                buffer[static_cast<std::size_t>(length)] = '\0';
                return fs::path(buffer.data());
            }
#endif
            if (argv0 == nullptr || *argv0 == '\0')
            {
                return {};
            }
            const fs::path invoked(argv0, fs::path::auto_format);
            return normalize(invoked.is_absolute()
                                 ? invoked
                                 : fs::current_path() / invoked);
        }

        [[nodiscard]] static bool is_command_token(std::string_view value)
        {
            if (value.empty())
            {
                return false;
            }
            for (const unsigned char character : value)
            {
                if (std::isalnum(character) == 0 && character != '-' &&
                    character != '_')
                {
                    return false;
                }
            }
            return true;
        }

        [[nodiscard]] static fs::path sibling_tool_path(
            const fs::path &executable, std::string_view tool_name)
        {
            if (executable.empty())
            {
                return {};
            }
            std::string filename(tool_name);
#ifdef _WIN32
            filename += ".exe";
#endif
            const fs::path tool = executable.parent_path() / filename;
            std::error_code code;
            if (!fs::is_regular_file(tool, code))
            {
                return {};
            }
#ifndef _WIN32
            if (access(tool.c_str(), X_OK) != 0)
            {
                return {};
            }
#endif
            return tool;
        }

        [[nodiscard]] static int launch_tool(const fs::path &tool, int argc,
                                             const char *const *argv,
                                             int first_argument,
                                             std::ostream &err)
        {
            std::vector<const char *> child_arguments;
            child_arguments.reserve(static_cast<std::size_t>(
                argc - first_argument + 1));
            const std::string tool_string = tool.string();
            child_arguments.push_back(tool_string.c_str());
            for (int index = first_argument; index < argc; ++index)
            {
                child_arguments.push_back(argv[index]);
            }
            child_arguments.push_back(nullptr);

#ifdef _WIN32
            const intptr_t result =
                _spawnv(_P_WAIT, tool_string.c_str(), child_arguments.data());
            if (result == -1)
            {
                const std::error_code launch_error(
                    errno, std::generic_category());
                err << "cora: failed to launch " << tool.string() << ": "
                    << launch_error.message() << '\n';
                return 2;
            }
            return static_cast<int>(result);
#else
            std::vector<char *> mutable_arguments;
            mutable_arguments.reserve(child_arguments.size());
            for (const char *argument : child_arguments)
                mutable_arguments.push_back(const_cast<char *>(argument));

            const pid_t child = fork();
            if (child < 0)
            {
                const std::error_code launch_error(
                    errno, std::generic_category());
                err << "cora: failed to launch " << tool.string() << ": "
                    << launch_error.message() << '\n';
                return 2;
            }
            if (child == 0)
            {
                execv(tool.c_str(), mutable_arguments.data());
                _exit(127);
            }

            int status = 0;
            while (waitpid(child, &status, 0) < 0)
            {
                if (errno == EINTR)
                    continue;
                const std::error_code wait_error(
                    errno, std::generic_category());
                err << "cora: failed waiting for " << tool.string() << ": "
                    << wait_error.message() << '\n';
                return 2;
            }
            if (WIFEXITED(status))
                return WEXITSTATUS(status);
            if (WIFSIGNALED(status))
                return 128 + WTERMSIG(status);
            return 2;
#endif
        }

        [[nodiscard]] static int delegate_tool(
            std::string_view tool_name, int argc, const char *const *argv,
            int first_argument, const fs::path &executable, std::ostream &err)
        {
            const fs::path tool = sibling_tool_path(executable, tool_name);
            if (tool.empty())
            {
                err << "cora: required tool '" << tool_name
                    << "' was not found beside the cora executable\n";
                return 2;
            }
            return launch_tool(tool, argc, argv, first_argument, err);
        }

        [[nodiscard]] std::optional<EmitKind> parseEmit(std::string_view text,
                                                        std::string &error)
        {
            if (text == "check")
                return EmitKind::Check;
            if (text == "stats")
                return EmitKind::Stats;
            if (text == "c")
                return EmitKind::C;
            if (text == "llvm-ir" || text == "llvm")
                return EmitKind::LLVMIR;
            if (text == "header")
                return EmitKind::Header;
            if (text == "ast")
                return EmitKind::Ast;
            if (text == "cir")
                return EmitKind::Cir;
            if (text == "air")
                return EmitKind::Air;
            if (text == "tokens")
                return EmitKind::Tokens;
            error = "unknown emit kind '" + std::string(text) + "'";
            return std::nullopt;
        }

        [[nodiscard]] std::string extensionFor(EmitKind kind)
        {
            switch (kind)
            {
            case EmitKind::C:
                return ".c";
            case EmitKind::LLVMIR:
                return ".ll";
            case EmitKind::Header:
                return ".h";
            case EmitKind::Ast:
                return ".ast";
            case EmitKind::Cir:
                return ".cir";
            case EmitKind::Air:
                return ".air";
            case EmitKind::Tokens:
                return ".tokens";
            default:
                return {};
            }
        }

        [[nodiscard]] bool hasParseErrors(const ast::AST &syntax)
        {
            return std::any_of(
                syntax.errors.begin(), syntax.errors.end(),
                [](const ast::ParseError &error)
                { return diag::is_error_severity(error.severity); });
        }

        void reportParseDiagnostics(const ast::AST &syntax,
                                    diag::DiagnosticEngine &diagnostics)
        {
            for (const ast::ParseError &error : syntax.errors)
            {
                diag::DiagnosticBuilder builder =
                    diagnostics.diag(error.id, error.span);
                if (builder.active())
                {
                    builder.message(error.message)
                        .help("Correct the syntax at the highlighted location "
                              "and add or change the expected token.");
                }
            }
        }

        void addDiagnosticOutput(diag::DiagnosticEngine &diagnostics,
                                 const core::SourceManager &sources,
                                 std::ostream &err)
        {
            diagnostics.add_output(diag::DiagnosticFormat::Terminal, sources,
                                   err);
        }

        void reportMessages(const std::vector<std::string> &messages,
                            diag::DiagnosticEngine &diagnostics)
        {
            for (const std::string &message : messages)
                diagnostics.error(message);
        }

        [[nodiscard]] std::vector<fs::path> discoverSources(
            const fs::path &directory, std::string &error)
        {
            std::vector<fs::path> result;
            std::error_code code;
            const fs::path source_directory = directory / "src";
            const fs::path root =
                fs::is_directory(source_directory, code) ? source_directory
                                                         : directory;
            for (const fs::directory_entry &entry :
                 fs::directory_iterator(root, code))
            {
                if (!entry.is_regular_file(code))
                    continue;
                if (entry.path().extension() == ".cora")
                    result.push_back(entry.path());
            }
            std::sort(result.begin(), result.end());
            if (result.empty())
                error = "no Cora source files found in " + root.string();
            return result;
        }

        [[nodiscard]] bool parseInputs(
            const std::vector<fs::path> &entries,
            const std::optional<Manifest> &manifest,
            std::vector<ParsedFile> &files, core::SourceManager &sm,
            diag::DiagnosticEngine &diagnostics,
            std::string &error)
        {
            std::deque<fs::path> pending;
            std::set<std::string> seen;
            for (const fs::path &entry : entries)
                pending.push_back(normalize(entry));

            while (!pending.empty())
            {
                const fs::path path = pending.front();
                pending.pop_front();
                const std::string key = path.string();
                if (!seen.insert(key).second)
                    continue;

                std::error_code code;
                if (!fs::is_regular_file(path, code))
                {
                    error = "cannot open source file: " + path.string();
                    return false;
                }
                const auto file_id = sm.load_file(path.string());
                if (!file_id)
                {
                    error = "cannot read source file: " + path.string();
                    return false;
                }

                ParsedFile parsed;
                parsed.path = path;
                parsed.ast.file_id = *file_id;
                const core::SourceFile *source_file = sm.get_file(*file_id);
                if (source_file == nullptr)
                {
                    error = "cannot access loaded source file: " + path.string();
                    return false;
                }
                parsed.ast.source.assign(source_file->GetContent());
                parsed.ast.tokens =
                    lexer::Lexer(parsed.ast.source).lex();
                parser::Parser parser(parsed.ast);
                (void)parser.parse();
                reportParseDiagnostics(parsed.ast, diagnostics);
                if (hasParseErrors(parsed.ast) || diagnostics.has_errors())
                {
                    return false;
                }

                // Resolve imports lazily: only reachable modules are parsed.
                if (parsed.ast.root != ast::Node::NNull)
                {
                    const auto &root = parsed.ast.data(parsed.ast.root);
                    const ast::IndexList declarations = parsed.ast.extra(
                        root.extra_data.at, root.extra_data.count);
                    for (const ast::Node::NIndex declaration : declarations)
                    {
                        if (parsed.ast.tag(declaration) !=
                            ast::Node::Tag::ImportDecl)
                            continue;
                        const support::ImportSyntax import =
                            support::parse_import_syntax(parsed.ast.tokenText(
                                parsed.ast.mainToken(declaration)));
                        std::string target = import.module;
                        if (target.empty())
                            continue;
                        std::vector<std::string> import_targets;
                        import_targets.push_back(target);
                        std::string module_path = target;
                        std::size_t scope = module_path.find("::");
                        while (scope != std::string::npos)
                        {
                            module_path.replace(scope, 2, "/");
                            scope = module_path.find("::", scope + 1);
                        }
                        if (module_path != target)
                            import_targets.push_back(module_path);
                        const std::size_t final_scope = target.rfind("::");
                        if (final_scope != std::string::npos)
                        {
                            std::string parent = target.substr(0, final_scope);
                            std::size_t parent_scope = parent.find("::");
                            while (parent_scope != std::string::npos)
                            {
                                parent.replace(parent_scope, 2, "/");
                                parent_scope = parent.find("::", parent_scope + 1);
                            }
                            import_targets.push_back(std::move(parent));
                        }

                        fs::path candidate;
                        bool resolved = false;
                        for (const std::string &import_target : import_targets)
                        {
                            fs::path relative(import_target);
                            if (relative.extension() != ".cora")
                                relative += ".cora";
                            std::vector<fs::path> candidates{
                                path.parent_path() / relative};
                            if (manifest)
                            {
                                candidates.push_back(manifest->root / "src" /
                                                     relative);
                                candidates.push_back(manifest->root / relative);
                            }
                            fs::path library_root =
                                manifest ? manifest->root : path.parent_path();
                            while (!library_root.empty())
                            {
                                candidates.push_back(library_root / "lib" /
                                                     relative);
                                const fs::path parent =
                                    library_root.parent_path();
                                if (parent == library_root)
                                    break;
                                library_root = parent;
                            }
                            for (const fs::path &possible : candidates)
                            {
                                if (fs::is_regular_file(possible, code))
                                {
                                    candidate = possible;
                                    resolved = true;
                                    break;
                                }
                            }
                            if (resolved)
                                break;
                        }
                        if (!resolved)
                        {
                            error = "cannot resolve import '" + target +
                                    "' from " + path.string();
                            return false;
                        }
                        pending.push_back(normalize(candidate));
                    }
                }

                files.push_back(std::move(parsed));
            }
            return true;
        }

        void reportDumpErrors(const Compilation &compilation,
                              diag::DiagnosticEngine &diagnostics)
        {
            reportMessages(compilation.lowered.errors, diagnostics);
            reportMessages(compilation.legacy_air.errors, diagnostics);
            reportMessages(compilation.cfg.errors, diagnostics);
        }

        [[nodiscard]] std::string dumpCfg(const air::CfgModule &cfg)
        {
            std::ostringstream out;
            out << "AIR functions=" << cfg.functions.size() << '\n';
            for (const air::CfgFunction &function : cfg.functions)
            {
                out << "function " << function.name << " {\n";
                for (const air::CfgBlock &block : function.blocks)
                {
                    out << "  bb" << block.id << ":\n";
                    for (const std::uint32_t index : block.instructions)
                    {
                        if (index >= function.instructions.size())
                            continue;
                        const air::CfgInstruction &instruction =
                            function.instructions[index];
                        out << "    ";
                        if (instruction.result != air::CfgNoValue)
                            out << "%v" << instruction.result << " = ";
                        out << air::cfgOpName(instruction.op);
                        if (instruction.op == air::CfgOp::Binary ||
                            instruction.op == air::CfgOp::Unary)
                            out << " op=" << static_cast<int>(instruction.token_op);
                        if (instruction.op == air::CfgOp::ConstInt)
                            out << ' ' << instruction.int_value;
                        if (instruction.op == air::CfgOp::ConstBool)
                            out << ' '
                                << (instruction.bool_value ? "true" : "false");
                        if (instruction.op == air::CfgOp::Call)
                        {
                            out << " @" << instruction.callee << '(';
                            for (std::size_t argument = 0;
                                 argument < instruction.args.size(); ++argument)
                            {
                                if (argument != 0)
                                    out << ", ";
                                out << "%v" << instruction.args[argument];
                            }
                            out << ')';
                        }
                        if (instruction.op == air::CfgOp::Branch)
                            out << " bb" << instruction.target;
                        if (instruction.op == air::CfgOp::CondBranch)
                            out << " %v" << instruction.lhs << ", bb"
                                << instruction.true_block << ", bb"
                                << instruction.false_block;
                        if (instruction.op == air::CfgOp::Return &&
                            instruction.lhs != air::CfgNoValue)
                            out << " %v" << instruction.lhs;
                        out << '\n';
                    }
                }
                out << "}\n";
            }
            return out.str();
        }

        [[nodiscard]] bool writeOutput(const fs::path &path,
                                       std::string_view content, std::ostream &out,
                                       std::string &error)
        {
            if (path == "-")
            {
                out << content;
                return true;
            }
            std::error_code code;
            if (path.has_parent_path())
                fs::create_directories(path.parent_path(), code);
            std::ofstream file(path, std::ios::binary);
            if (!file)
            {
                error = "cannot write output: " + path.string();
                return false;
            }
            file.write(content.data(),
                       static_cast<std::streamsize>(content.size()));
            if (!file)
            {
                error = "failed while writing output: " + path.string();
                return false;
            }
            return true;
        }

        [[nodiscard]] static const mytoml::toml *tool_config_section(
            const mytoml::toml &document, std::string_view tool)
        {
            if (document.contains("tool"))
            {
                const mytoml::toml &tools = document.at("tool");
                if (tools.is_table() && tools.contains(std::string(tool)))
                    return &tools.at(std::string(tool));
            }
            return &document;
        }

        [[nodiscard]] static std::optional<mytoml::toml> load_tool_config(
            const std::vector<std::string> &paths,
            const std::optional<fs::path> &explicit_path,
            std::string_view tool, std::string &error)
        {
            fs::path search = paths.empty() ? fs::current_path()
                                            : fs::path(paths.front());
            std::error_code code;
            if (!fs::is_directory(search, code))
                search = search.parent_path();
            if (search.empty())
                search = fs::current_path();

            fs::path config_path;
            if (explicit_path)
                config_path = *explicit_path;
            else
            {
                const std::string standalone =
                    tool == "fmt" ? "corafmt.toml" : "coravet.toml";
                for (;;)
                {
                    for (const std::string &name :
                         {standalone, std::string("cora.toml")})
                    {
                        const fs::path candidate = search / name;
                        if (fs::is_regular_file(candidate, code))
                        {
                            config_path = candidate;
                            break;
                        }
                    }
                    if (!config_path.empty())
                        break;
                    const fs::path parent = search.parent_path();
                    if (parent.empty() || parent == search)
                        break;
                    search = parent;
                }
            }

            if (config_path.empty())
                return std::nullopt;
            std::ifstream input(config_path, std::ios::binary);
            if (!input)
            {
                error = "cannot open tool config: " + config_path.string();
                return std::nullopt;
            }
            try
            {
                return mytoml::toml::parse(input);
            }
            catch (const std::exception &exception)
            {
                error = "invalid tool config '" + config_path.string() +
                        "': " + exception.what();
                return std::nullopt;
            }
        }

        [[nodiscard]] static bool config_bool(const mytoml::toml *table,
                                              const char *key, bool fallback)
        {
            if (table == nullptr || !table->is_table() ||
                !table->contains(key))
                return fallback;
            const mytoml::toml &value = table->at(key);
            return value.is_boolean() ? value.as_boolean() : fallback;
        }

        [[nodiscard]] static std::int64_t config_integer(
            const mytoml::toml *table, const char *key, std::int64_t fallback)
        {
            if (table == nullptr || !table->is_table() ||
                !table->contains(key))
                return fallback;
            const mytoml::toml &value = table->at(key);
            return value.is_integer() ? value.as_integer() : fallback;
        }

        [[nodiscard]] static std::string join_function_signature_lines(
            std::string_view source, const ast::AST &syntax)
        {
            std::string result;
            std::size_t copied_until = 0;
            for (std::size_t index = 0; index + 1 < syntax.tokens.size(); ++index)
            {
                const auto current_index =
                    static_cast<ast::Node::TIndex>(index);
                const auto next_index =
                    static_cast<ast::Node::TIndex>(index + 1);
                const Token current = syntax.token(current_index);
                const Token next = syntax.token(next_index);
                if (current.tag == Token::Tag::T_EOF ||
                    next.tag == Token::Tag::T_EOF ||
                    current.loc.end > next.loc.start)
                    continue;

                const std::string_view current_text = syntax.tokenText(current_index);
                const bool signature_continuation =
                    current_text == "pub" || current_text == "export" ||
                    current_text == "extern" || current_text == "func" ||
                    current_text == "fn" ||
                    (current.tag == Token::Tag::T_IDENT &&
                     next.tag == Token::Tag::T_LPAREN) ||
                    (current.tag == Token::Tag::T_RPAREN &&
                     next.tag == Token::Tag::T_ARROW) ||
                    (current.tag == Token::Tag::T_ARROW &&
                     next.tag == Token::Tag::T_IDENT) ||
                    (current.tag == Token::Tag::T_IDENT &&
                     next.tag == Token::Tag::T_LCURLY);
                if (!signature_continuation)
                    continue;

                const std::string_view gap =
                    source.substr(current.loc.end,
                                  next.loc.start - current.loc.end);
                if (gap.find_first_of("\r\n") == std::string_view::npos)
                    continue;
                bool whitespace_only = true;
                for (const unsigned char character : gap)
                {
                    if (!std::isspace(character))
                    {
                        whitespace_only = false;
                        break;
                    }
                }
                if (!whitespace_only || current.loc.end < copied_until)
                    continue;

                result.append(source.substr(copied_until,
                                            current.loc.end - copied_until));
                result.push_back(' ');
                copied_until = next.loc.start;
            }
            if (copied_until == 0)
                return std::string(source);
            result.append(source.substr(copied_until));
            return result;
        }

        [[nodiscard]] static std::string format_source(
            std::string_view source, const ast::AST &syntax,
            std::size_t indent_width, bool use_tabs)
        {
            std::string output;
            output.reserve(source.size());
            std::size_t depth = 0;
            std::size_t token_index = 0;
            std::size_t offset = 0;
            while (offset < source.size())
            {
                const std::size_t line_end = source.find_first_of("\r\n", offset);
                const std::size_t end =
                    line_end == std::string_view::npos ? source.size() : line_end;
                std::string_view line = source.substr(offset, end - offset);
                const std::size_t first = line.find_first_not_of(" \t");
                if (first != std::string_view::npos)
                {
                    line.remove_prefix(first);
                    const std::size_t last = line.find_last_not_of(" \t");
                    if (last == std::string_view::npos)
                        line = {};
                    else
                        line = line.substr(0, last + 1);
                }
                while (token_index < syntax.tokens.size() &&
                       syntax.token(static_cast<ast::Node::TIndex>(token_index))
                               .loc.end <= offset)
                {
                    ++token_index;
                }
                if (!line.empty())
                {
                    std::size_t line_depth = depth;
                    if (token_index < syntax.tokens.size())
                    {
                        const Token first_token = syntax.token(
                            static_cast<ast::Node::TIndex>(token_index));
                        if (first_token.tag == Token::Tag::T_RCURLY &&
                            first_token.loc.start <= offset + first &&
                            line_depth > 0)
                        {
                            --line_depth;
                        }
                    }
                    const std::size_t indent =
                        use_tabs ? line_depth : line_depth * indent_width;
                    output.append(indent, use_tabs ? '\t' : ' ');
                    output.append(line);
                }
                while (token_index < syntax.tokens.size())
                {
                    const Token token = syntax.token(
                        static_cast<ast::Node::TIndex>(token_index));
                    if (token.loc.start >= end)
                    {
                        break;
                    }
                    if (token.tag == Token::Tag::T_LCURLY)
                    {
                        ++depth;
                    }
                    else if (token.tag == Token::Tag::T_RCURLY && depth > 0)
                    {
                        --depth;
                    }
                    ++token_index;
                }
                if (line_end != std::string_view::npos)
                {
                    if (source[line_end] == '\r' && line_end + 1 < source.size() &&
                        source[line_end + 1] == '\n')
                        offset = line_end + 2;
                    else
                        offset = line_end + 1;
                    output.push_back('\n');
                }
                else
                    offset = source.size();
            }
            if (output.empty() || output.back() != '\n')
                output.push_back('\n');
            return output;
        }

        [[nodiscard]] static int run_tool_command(
            std::string_view tool, int argc, const char *const *argv,
            std::ostream &out, std::ostream &err)
        {
            const bool formatter = tool == "fmt";
            argparse::ArgumentParser parser(
                formatter ? "cora fmt" : "cora vet",
                formatter ? "Format Cora source files"
                          : "Analyze Cora source files without code generation");
            parser.add_argument("paths")
                .nargs('+')
                .metavar("PATH")
                .help("Cora source files or project directories");
            parser.add_argument("--config")
                .metavar("PATH")
                .help("use an explicit TOML configuration file");
            if (formatter)
            {
                parser.add_argument("--check")
                    .action("store_true")
                    .help("report files that need formatting without writing");
                parser.add_argument("--stdout")
                    .action("store_true")
                    .help("write formatted source to standard output");
            }
            else
            {
                parser.add_argument("--manifest")
                    .metavar("PATH")
                    .help("use an explicit cora.toml manifest");
                parser.add_argument("--no-manifest")
                    .action("store_true")
                    .help("do not discover project manifests");
                parser.add_argument("--no-cache")
                    .action("store_true")
                    .help("do not read or write the analysis cache");
            }

            std::vector<char *> arguments;
            arguments.reserve(static_cast<std::size_t>(argc));
            for (int index = 0; index < argc; ++index)
                arguments.push_back(const_cast<char *>(argv[index]));
            const argparse::ArgumentParser::Namespace *parsed = nullptr;
            try
            {
                parsed = &parser.parse_args(argc, arguments.data());
            }
            catch (const argparse::HelpError &)
            {
                parser.print_help(out);
                return 0;
            }
            catch (const argparse::ArgumentError &exception)
            {
                err << (formatter ? "cora fmt: " : "cora vet: ")
                    << exception.what() << '\n';
                parser.print_usage(err);
                return 2;
            }

            std::vector<std::string> paths = parsed->raw_values("paths");
            std::optional<fs::path> config_path;
            if (parsed->provided("config"))
                config_path = fs::path(parsed->get<std::string>("config"));
            std::string config_error;
            const auto config =
                load_tool_config(paths, config_path, formatter ? "fmt" : "vet",
                                 config_error);
            if (!config_error.empty())
            {
                err << config_error << '\n';
                return 2;
            }
            const mytoml::toml *settings =
                config ? tool_config_section(*config, formatter ? "fmt" : "vet")
                       : nullptr;

            if (formatter)
            {
                if (settings != nullptr && settings->is_table() &&
                    settings->contains("indent_width") &&
                    !settings->at("indent_width").is_integer())
                {
                    err << "cora fmt: indent_width must be an integer\n";
                    return 2;
                }
                if (settings != nullptr && settings->is_table() &&
                    settings->contains("use_tabs") &&
                    !settings->at("use_tabs").is_boolean())
                {
                    err << "cora fmt: use_tabs must be a boolean\n";
                    return 2;
                }
                const std::int64_t configured_width =
                    config_integer(settings, "indent_width", 4);
                if (configured_width < 1 || configured_width > 16)
                {
                    err << "cora fmt: indent_width must be between 1 and 16\n";
                    return 2;
                }
                const bool check =
                    (parsed->provided("check") && parsed->get<bool>("check"));
                const bool to_stdout =
                    parsed->provided("stdout") && parsed->get<bool>("stdout");
                std::vector<std::string> source_paths;
                for (const std::string &raw_path : paths)
                {
                    const fs::path path(raw_path);
                    std::error_code code;
                    if (fs::is_directory(path, code))
                    {
                        std::string discovery_error;
                        const auto discovered =
                            discoverSources(path, discovery_error);
                        if (discovered.empty())
                        {
                            err << "cora fmt: " << discovery_error << '\n';
                            return 2;
                        }
                        for (const fs::path &source_path : discovered)
                            source_paths.push_back(source_path.string());
                    }
                    else
                        source_paths.push_back(raw_path);
                }
                bool changed = false;
                for (const std::string &raw_path : source_paths)
                {
                    const fs::path path(raw_path);
                    std::ifstream input(path, std::ios::binary);
                    if (!input)
                    {
                        err << "cora fmt: cannot read " << path.string() << '\n';
                        return 2;
                    }
                    std::ostringstream content;
                    content << input.rdbuf();
                    const std::string source = content.str();
                    core::SourceManager source_manager;
                    const auto file_id =
                        source_manager.add_virtual_file(path.string(), source);
                    diag::DiagnosticOptions diagnostic_options;
                    diagnostic_options.show_summary = false;
                    diag::DiagnosticEngine diagnostics(diagnostic_options);
                    addDiagnosticOutput(diagnostics, source_manager, err);
                    ast::AST syntax_ast;
                    syntax_ast.file_id = file_id;
                    syntax_ast.source = source;
                    syntax_ast.tokens = lexer::Lexer(syntax_ast.source).lex();
                    parser::Parser source_parser(syntax_ast);
                    const ast::AST &syntax = source_parser.parse();
                    reportParseDiagnostics(syntax, diagnostics);
                    if (hasParseErrors(syntax))
                    {
                        diagnostics.finish();
                        return 1;
                    }
                    diagnostics.finish();
                    const std::string joined =
                        join_function_signature_lines(source, syntax);
                    core::SourceManager formatted_sources;
                    const auto formatted_file =
                        formatted_sources.add_virtual_file(path.string(), joined);
                    diag::DiagnosticOptions formatted_options;
                    formatted_options.show_summary = false;
                    diag::DiagnosticEngine formatted_diagnostics(
                        formatted_options);
                    addDiagnosticOutput(formatted_diagnostics,
                                        formatted_sources, err);
                    ast::AST formatted_ast;
                    formatted_ast.file_id = formatted_file;
                    formatted_ast.source = joined;
                    formatted_ast.tokens =
                        lexer::Lexer(formatted_ast.source).lex();
                    parser::Parser formatted_parser(formatted_ast);
                    const ast::AST &formatted_syntax =
                        formatted_parser.parse();
                    reportParseDiagnostics(formatted_syntax,
                                           formatted_diagnostics);
                    if (hasParseErrors(formatted_syntax))
                    {
                        formatted_diagnostics.finish();
                        return 1;
                    }
                    formatted_diagnostics.finish();
                    const std::string formatted =
                        format_source(joined, formatted_syntax,
                                      static_cast<std::size_t>(configured_width),
                                      config_bool(settings, "use_tabs", false));
                    if (formatted == source)
                        continue;
                    changed = true;
                    if (to_stdout)
                        out << formatted;
                    else if (!check)
                    {
                        std::ofstream output(path, std::ios::binary);
                        if (!output)
                        {
                            err << "cora fmt: cannot write " << path.string()
                                << '\n';
                            return 2;
                        }
                        output.write(formatted.data(),
                                     static_cast<std::streamsize>(formatted.size()));
                        if (!output)
                        {
                            err << "cora fmt: failed writing " << path.string()
                                << '\n';
                            return 2;
                        }
                    }
                    else
                    {
                        diag::DiagnosticOptions check_options;
                        check_options.show_summary = false;
                        diag::DiagnosticEngine check_diagnostics(check_options);
                        addDiagnosticOutput(check_diagnostics, source_manager,
                                           err);
                        const std::uint32_t source_end =
                            source.size() <=
                                    std::numeric_limits<std::uint32_t>::max()
                                ? static_cast<std::uint32_t>(source.size())
                                : std::numeric_limits<std::uint32_t>::max();
                        const core::SourceSpan source_span{
                            file_id, 0, source_end};
                        auto diagnostic = check_diagnostics.warning(
                            "source needs formatting");
                        diagnostic.primary(source_span, "formatting differs")
                            .note("Run `cora fmt " + path.string() +
                                  "` to apply formatting.");
                        if (source.size() <=
                            std::numeric_limits<std::uint32_t>::max())
                            diagnostic.suggest(source_span, formatted,
                                               "replace with formatted source");
                        diagnostic.emit();
                        check_diagnostics.finish();
                    }
                }
                return check && changed ? 1 : 0;
            }

            if (settings != nullptr && settings->is_table() &&
                settings->contains("verbose") &&
                !settings->at("verbose").is_boolean())
            {
                err << "cora vet: verbose must be a boolean\n";
                return 2;
            }
            if (settings != nullptr && settings->is_table() &&
                settings->contains("cache") &&
                !settings->at("cache").is_boolean())
            {
                err << "cora vet: cache must be a boolean\n";
                return 2;
            }
            std::optional<Manifest> manifest;
            const bool no_manifest =
                parsed->provided("no_manifest") &&
                parsed->get<bool>("no_manifest");
            if (parsed->provided("manifest") && !no_manifest)
            {
                manifest = loadManifest(
                    fs::path(parsed->get<std::string>("manifest")), config_error);
                if (!manifest)
                {
                    err << "cora vet: " << config_error << '\n';
                    return 2;
                }
            }
            std::vector<fs::path> entries;
            for (const std::string &raw_path : paths)
            {
                const fs::path path(raw_path);
                std::error_code code;
                if (fs::is_directory(path, code))
                {
                    if (!manifest && !no_manifest)
                    {
                        std::string discovery_error;
                        manifest = findManifest(path, discovery_error);
                    }
                    if (manifest && !manifest->entry.empty())
                        entries.push_back(manifest->entry);
                    else
                    {
                        std::string discovery_error;
                        const auto found = discoverSources(path, discovery_error);
                        if (found.empty())
                        {
                            err << "cora vet: " << discovery_error << '\n';
                            return 2;
                        }
                        entries.insert(entries.end(), found.begin(), found.end());
                    }
                }
                else if (fs::is_regular_file(path, code))
                {
                    entries.push_back(path);
                    if (!manifest && !no_manifest)
                    {
                        std::string discovery_error;
                        manifest = findManifest(path.parent_path(), discovery_error);
                    }
                }
                else
                {
                    err << "cora vet: no such file or directory: " << raw_path
                        << '\n';
                    return 2;
                }
            }
            if (entries.empty())
            {
                err << "cora vet: no input files\n";
                return 2;
            }
            core::SourceManager sources;
            std::vector<ParsedFile> files;
            diag::DiagnosticOptions parse_options;
            parse_options.show_summary = false;
            diag::DiagnosticEngine parse_diagnostics(parse_options);
            addDiagnosticOutput(parse_diagnostics, sources, err);
            if (!parseInputs(entries, manifest, files, sources,
                             parse_diagnostics, config_error))
            {
                parse_diagnostics.finish();
                if (!config_error.empty())
                    err << config_error << '\n';
                return 1;
            }
            parse_diagnostics.finish();
            const bool use_cache =
                config_bool(settings, "cache", true) &&
                !(parsed->provided("no_cache") &&
                  parsed->get<bool>("no_cache"));
            fs::path cache_path;
            if (use_cache)
            {
                std::ostringstream cache_input;
                for (const ParsedFile &file : files)
                {
                    const std::string path = file.path.generic_string();
                    cache_input << path.size() << ':' << path << ':'
                                << file.ast.source.size() << ':'
                                << file.ast.source;
                }
                const std::string key = crypto::SHA256::hash(
                                            "cora-vet-v1\n" + cache_input.str())
                                            .hex();
                const fs::path cache_root =
                    manifest ? manifest->root : entries.front().parent_path();
                cache_path = cache_root / ".cora-cache" / "vet" / (key + ".ok");
                std::error_code cache_error;
                if (fs::is_regular_file(cache_path, cache_error))
                {
                    std::ifstream marker(cache_path, std::ios::binary);
                    std::string marker_contents;
                    std::getline(marker, marker_contents);
                    if (marker && marker_contents == "Cora vet analysis passed")
                    {
                        if (config_bool(settings, "verbose", false))
                            out << "vet cache hit: " << files.size()
                                << " source file(s)\n";
                        return 0;
                    }
                }
            }
            std::vector<frontend::SourceUnit> units;
            for (const ParsedFile &file : files)
                units.push_back(
                    {&file.ast, file.path.string(), file.path.stem().string(),
                     file.ast.file_id});
            frontend::LowerResult lowered = frontend::lower(units);
            if (!lowered.ok())
            {
                diag::DiagnosticOptions options;
                options.show_summary = false;
                diag::DiagnosticEngine diagnostics(options);
                addDiagnosticOutput(diagnostics, sources, err);
                reportMessages(lowered.errors, diagnostics);
                diagnostics.finish();
                return 1;
            }
            sema::SymbolTable symbols;
            std::vector<std::string> name_errors;
            diag::DiagnosticOptions analysis_options;
            analysis_options.show_summary = false;
            diag::DiagnosticEngine analysis_diagnostics(analysis_options);
            addDiagnosticOutput(analysis_diagnostics, sources, err);
            if (!sema::NameResolver{}.resolve(lowered.cir, symbols, name_errors))
            {
                reportMessages(name_errors, analysis_diagnostics);
                analysis_diagnostics.finish();
                return 1;
            }
            const air::AIRModule analysis =
                air::SemanticAnalyzer{}.analyze(lowered.cir);
            const auto borrow_errors =
                sema::BorrowChecker{}.check(lowered.cir);
            if (!analysis.verified || !borrow_errors.empty())
            {
                reportMessages(analysis.errors, analysis_diagnostics);
                for (const sema::BorrowError &borrow : borrow_errors)
                {
                    diag::DiagnosticBuilder builder =
                        analysis_diagnostics.error(borrow.message);
                    if (borrow.span.is_valid())
                        builder.primary(borrow.span);
                    if (borrow.message == "binding is declared more than once")
                        builder.help(
                            "Rename the declaration or remove the duplicate binding.");
                    else if (borrow.message ==
                             "borrowed value has no valid owner")
                        builder.help(
                            "Use a value with a valid owner before borrowing it.");
                }
                analysis_diagnostics.finish();
                return 1;
            }
            if (use_cache)
            {
                std::error_code cache_error;
                fs::create_directories(cache_path.parent_path(), cache_error);
                if (!cache_error)
                {
                    std::ofstream marker(cache_path, std::ios::binary);
                    if (!marker)
                        cache_error = std::make_error_code(
                            std::errc::permission_denied);
                    else
                    {
                        marker << "Cora vet analysis passed\n";
                        if (!marker)
                            cache_error =
                                std::make_error_code(std::errc::io_error);
                    }
                }
                if (cache_error)
                    analysis_diagnostics
                        .warning("unable to write analysis cache: " +
                                 cache_error.message())
                        .help("Check that the cache directory is writable, "
                              "or use --no-cache.");
            }
            analysis_diagnostics.finish();
            if (config_bool(settings, "verbose", false))
                out << "vet passed: " << files.size() << " source file(s)\n";
            return 0;
        }
    } // namespace

    int Driver::run_tool(std::string_view tool, int argc,
                         const char *const *argv, std::ostream &out,
                         std::ostream &err) const
    {
        if (tool != "fmt" && tool != "vet")
        {
            err << "cora: unsupported tool '" << tool << "'\n";
            return 2;
        }
        return run_tool_command(tool, argc, argv, out, err);
    }

    int Driver::run(int argc, const char *const *argv, std::ostream &out,
                    std::ostream &err) const
    {
        const fs::path executable =
            executable_path(argc > 0 ? argv[0] : nullptr);
        const std::string executable_name = executable.stem().string();
        if (executable_name == "cora-fmt" || executable_name == "cora-vet")
        {
            std::vector<const char *> tool_arguments;
            tool_arguments.reserve(static_cast<std::size_t>(argc + 1));
            const std::string_view tool =
                executable_name == "cora-fmt" ? "fmt" : "vet";
            tool_arguments.push_back(tool == "fmt" ? "cora fmt" : "cora vet");
            for (int index = 1; index < argc; ++index)
                tool_arguments.push_back(argv[index]);
            return run_tool(tool, static_cast<int>(tool_arguments.size()),
                            tool_arguments.data(), out, err);
        }

        if (argc > 1 && std::string_view(argv[1]) == "vet")
        {
            return delegate_tool("cora-vet", argc, argv, 2, executable, err);
        }

        if (argc > 1 && std::string_view(argv[1]) == "fmt")
        {
            return delegate_tool("cora-fmt", argc, argv, 2, executable, err);
        }

        if (argc > 1 && argv[1][0] != '-' && is_command_token(argv[1]))
        {
            const std::string_view command = argv[1];
            const bool builtin = command == "build" || command == "check" ||
                                 command == "help";
            std::error_code code;
            const bool existing_input = fs::exists(fs::path(argv[1]), code);
            if (!builtin && !existing_input)
            {
                const std::string tool_name = "cora-" + std::string(command);
                const fs::path tool = sibling_tool_path(executable, tool_name);
                if (!tool.empty())
                {
                    return launch_tool(tool, argc, argv, 2, err);
                }
                err << "cora: unknown command '" << command
                    << "' (no sibling executable named '" << tool_name
                    << "' was found)\n";
                return 2;
            }
        }

        argparse::ArgumentParser parser(
            "cora", "The Cora programming language compiler");
        parser.add_argument("paths")
            .nargs('*')
            .required(false)
            .metavar("PATH")
            .help("source files, project directories, or a project root");
        parser.add_argument("-o", "--output")
            .metavar("PATH")
            .help("write the artifact to PATH (or use PATH as an output directory)");
        parser.add_argument("--out-dir")
            .metavar("DIR")
            .help("write emitted artifacts into DIR");
        parser.add_argument("--emit-header")
            .action("store_true")
            .help("also emit a C-compatible header next to the C source");
        parser.add_argument("--emit")
            .action("append")
            .default_value("c")
            .metavar("KIND")
            .help("emit check, stats, c, llvm-ir, ast, cir, air, or tokens");
        parser.add_argument("--manifest")
            .metavar("PATH")
            .help("use an explicit cora.toml manifest");
        parser.add_argument("--cache-dir")
            .metavar("DIR")
            .help("store reusable compiler artifacts in DIR");
        parser.add_argument("--no-cache")
            .action("store_true")
            .help("do not read or write compiler cache artifacts");
        parser.add_argument("--no-manifest")
            .action("store_true")
            .help("ignore cora.toml and compile the given source files directly");
        parser.add_argument("-v", "--verbose")
            .action("store_true")
            .help("print stage and artifact information");
        parser.add_argument("--version")
            .action("store_true")
            .help("print the compiler version");

        std::vector<char *> arguments;
        arguments.reserve(static_cast<std::size_t>(argc));
        for (int index = 0; index < argc; ++index)
            arguments.push_back(const_cast<char *>(argv[index]));

        const argparse::ArgumentParser::Namespace *parsed = nullptr;
        try
        {
            parsed = &parser.parse_args(argc, arguments.data());
        }
        catch (const argparse::HelpError &)
        {
            parser.print_help(out);
            return 0;
        }
        catch (const argparse::ArgumentError &exception)
        {
            err << "cora: " << exception.what() << '\n';
            parser.print_usage(err);
            return 2;
        }

        Options options;
        options.verbose = parsed->provided("verbose") && parsed->get<bool>("verbose");
        options.version = parsed->provided("version") && parsed->get<bool>("version");
        if (options.version)
        {
            out << "cora 0.1.0 (Cora compiler)\n";
            return 0;
        }
        if (parsed->provided("output"))
            options.output = fs::path(parsed->get<std::string>("output"));
        options.emit_header =
            parsed->provided("emit_header") && parsed->get<bool>("emit_header");
        if (parsed->provided("out_dir"))
            options.out_dir = fs::path(parsed->get<std::string>("out_dir"));
        if (parsed->provided("manifest"))
            options.manifest = fs::path(parsed->get<std::string>("manifest"));
        if (parsed->provided("cache_dir"))
            options.cache_dir = fs::path(parsed->get<std::string>("cache_dir"));
        options.cache_enabled =
            !parsed->provided("no_cache") || !parsed->get<bool>("no_cache");
        const bool no_manifest =
            parsed->provided("no_manifest") && parsed->get<bool>("no_manifest");
        if (parsed->has("paths"))
            options.paths = parsed->raw_values("paths");

        bool project_command = false;
        if (!options.paths.empty())
        {
            const std::string &first = options.paths.front();
            if (first == "build" || first == "check" || first == "help")
            {
                if (first == "help")
                {
                    parser.print_help(out);
                    return 0;
                }
                options.check = first == "check";
                options.paths.erase(options.paths.begin());
                project_command = true;
            }
        }
        if (options.paths.empty())
        {
            if (!project_command)
            {
                parser.print_usage(err);
                return 2;
            }
            options.paths.push_back(".");
        }

        if (parsed->has("emit"))
            options.emits = parsed->raw_values("emit");
        if (options.emits.empty())
            options.emits.push_back(options.check ? "check" : "c");
        if (options.check && options.emits.size() == 1 &&
            options.emits.front() == "c" && !parsed->provided("emit"))
            options.emits.front() = "check";

        std::vector<EmitKind> emits;
        for (const std::string &text : options.emits)
        {
            std::string message;
            const auto kind = parseEmit(text, message);
            if (!kind)
            {
                err << "cora: " << message << '\n';
                return 2;
            }
            emits.push_back(*kind);
        }
        const bool produces_artifacts = options.emit_header ||
                                        std::any_of(emits.begin(), emits.end(), [](EmitKind kind)
                                                    { return kind != EmitKind::Check &&
                                                             kind != EmitKind::Stats; });

        std::optional<Manifest> manifest;
        std::string manifest_error;
        if (options.manifest && !no_manifest)
        {
            manifest = loadManifest(*options.manifest, manifest_error);
            if (!manifest)
            {
                err << "cora: " << manifest_error << '\n';
                return 2;
            }
        }

        std::vector<fs::path> entries;
        for (const std::string &raw_path : options.paths)
        {
            const fs::path path(raw_path);
            std::error_code code;
            if (fs::is_directory(path, code))
            {
                if (!manifest && !no_manifest)
                {
                    std::string discovery_error;
                    if (const auto found = findManifest(path, discovery_error))
                        manifest = found;
                }
                if (manifest && !manifest->entry.empty())
                {
                    entries.push_back(manifest->entry);
                }
                else
                {
                    std::string discovery_error;
                    const std::vector<fs::path> discovered =
                        discoverSources(path, discovery_error);
                    if (discovered.empty())
                    {
                        err << "cora: " << discovery_error << '\n';
                        return 2;
                    }
                    entries.insert(entries.end(), discovered.begin(),
                                   discovered.end());
                }
            }
            else if (fs::is_regular_file(path, code))
            {
                entries.push_back(path);
                if (!manifest && !no_manifest)
                {
                    std::string discovery_error;
                    if (const auto found =
                            findManifest(path.parent_path(), discovery_error))
                        manifest = found;
                }
            }
            else
            {
                err << "cora: no such file or directory: " << raw_path
                    << '\n';
                return 2;
            }
        }
        if (entries.empty())
        {
            err << "cora: no input files\n";
            return 2;
        }

        const auto start_time = std::chrono::steady_clock::now();
        core::SourceManager sources;
        std::vector<ParsedFile> files;
        diag::DiagnosticOptions parse_options;
        parse_options.show_summary = false;
        diag::DiagnosticEngine parse_diagnostics(parse_options);
        addDiagnosticOutput(parse_diagnostics, sources, err);
        std::string error;
        if (!parseInputs(entries, manifest, files, sources, parse_diagnostics,
                         error))
        {
            parse_diagnostics.finish();
            if (!error.empty())
            {
                err << error;
                if (error.back() != '\n')
                    err << '\n';
            }
            return 1;
        }
        parse_diagnostics.finish();

        std::vector<frontend::SourceUnit> units;
        units.reserve(files.size());
        for (const ParsedFile &file : files)
        {
            frontend::SourceUnit unit;
            unit.ast = &file.ast;
            unit.path = file.path.string();
            unit.module_name = file.path.stem().string();
            unit.file_id = file.ast.file_id;
            units.push_back(std::move(unit));
        }

        fs::path project_root;
        if (manifest)
        {
            project_root = manifest->root;
        }
        else
        {
            project_root = normalize(fs::path(options.paths.front()));
            std::error_code root_error;
            if (!fs::is_directory(project_root, root_error))
                project_root = project_root.parent_path();
        }

        crypto::SHA256 source_hasher;
        source_hasher.update("cora-cir-cache-v1\n");
        for (const ParsedFile &file : files)
        {
            const std::string relative_path =
                file.path.lexically_relative(project_root).generic_string();
            source_hasher.update(relative_path);
            source_hasher.update(std::string_view("\0", 1));
            source_hasher.update(file.ast.source);
            source_hasher.update(std::string_view("\0", 1));
        }
        const core::Digest cir_key = source_hasher.finalize();
        fs::path cache_root = project_root / ".cora-cache";
        if (options.cache_dir)
            cache_root = normalize(*options.cache_dir);
        else if (const char *cache_dir = std::getenv("CORA_CACHE_DIR"))
        {
            if (*cache_dir != '\0')
                cache_root = normalize(fs::path(cache_dir));
        }
        cache::ContentAddressedStorage cir_cache(
            cache_root, options.cache_enabled ? cache::CachePolicy::Enabled
                                              : cache::CachePolicy::Disabled);
        const fs::path cir_cache_path = cir_cache.pathFor(
            cache::CacheNamespace::CIR, cir_key, "cir", ".cir");

        Compilation compilation;
        diag::DiagnosticOptions diagnostic_options;
        diagnostic_options.show_summary = false;
        diag::DiagnosticEngine diagnostics(diagnostic_options);
        addDiagnosticOutput(diagnostics, sources, err);
        std::string cache_error;
        const auto cache_lookup =
            options.cache_enabled
                ? cir_cache.lookup(cache::CacheNamespace::CIR, cir_key, "cir",
                                   ".cir")
                : cache::CacheLookup{};
        if (options.cache_enabled && !cache_lookup.hit)
            cache_error = cache_lookup.reason;
        const auto cached_bytes =
            cache_lookup.hit ? cir_cache.read(cache_lookup.path, &cache_error)
                             : std::nullopt;
        const auto cached_cir =
            cached_bytes
                ? cir::Reader::read(*cached_bytes, cir_key, &cache_error)
                : std::nullopt;
        if (cached_cir)
        {
            compilation.lowered.cir = *cached_cir;
            if (options.verbose)
                out << "CIR cache hit: " << cir_cache_path.string() << '\n';
        }
        else
        {
            if (options.verbose)
                out << (options.cache_enabled ? "CIR cache miss"
                                              : "CIR cache disabled");
            if (options.verbose && !cache_error.empty())
                out << ": " << cache_error;
            if (options.verbose)
                out << '\n';
            compilation.lowered = frontend::lower(units);
        }
        if (!compilation.lowered.ok())
        {
            reportDumpErrors(compilation, diagnostics);
            diagnostics.finish();
            return 1;
        }
        if (!cached_cir && options.cache_enabled)
        {
            const std::vector<std::uint8_t> bytes =
                cir::Writer::write(compilation.lowered.cir, cir_key);
            const auto write_result =
                cir_cache.put(cache::CacheNamespace::CIR, cir_key, "cir",
                              ".cir", bytes);
            if (!write_result.published)
                diagnostics.warning("unable to write CIR cache: " +
                                    write_result.error);
        }

        sema::SymbolTable symbols;
        std::vector<std::string> name_errors;
        if (!sema::NameResolver{}.resolve(compilation.lowered.cir, symbols,
                                          name_errors))
        {
            reportMessages(name_errors, diagnostics);
            diagnostics.finish();
            return 1;
        }

        compilation.legacy_air =
            air::SemanticAnalyzer{}.analyze(compilation.lowered.cir);
        const auto borrow_errors =
            sema::BorrowChecker{}.check(compilation.lowered.cir);
        if (!compilation.legacy_air.verified || !borrow_errors.empty())
        {
            reportDumpErrors(compilation, diagnostics);
            for (const sema::BorrowError &borrow : borrow_errors)
            {
                diag::DiagnosticBuilder builder =
                    diagnostics.error(borrow.message);
                if (borrow.span.is_valid())
                    builder.primary(borrow.span);
            }
            diagnostics.finish();
            return 1;
        }

        compilation.cfg = air::lowerToCfg(compilation.lowered.cir);
        if (!compilation.cfg.verified)
        {
            reportDumpErrors(compilation, diagnostics);
            diagnostics.finish();
            return 1;
        }
        compilation.cfg.module_id = files.front().path.stem().string();

        const bool wants_c =
            options.emit_header ||
            std::find(emits.begin(), emits.end(), EmitKind::C) != emits.end() ||
            std::find(emits.begin(), emits.end(), EmitKind::Header) != emits.end();
        const bool wants_llvm =
            std::find(emits.begin(), emits.end(), EmitKind::LLVMIR) !=
            emits.end();
        if (wants_c)
            compilation.c_source = codegen::CBackend{}.generate(
                compilation.lowered.cir, compilation.legacy_air, sources);
        if (options.emit_header ||
            std::find(emits.begin(), emits.end(), EmitKind::Header) != emits.end())
            compilation.c_header = codegen::CBackend{}.generateHeader(
                compilation.lowered.cir, compilation.legacy_air);
        if (wants_llvm)
            compilation.llvm_ir = codegen::LLVMBackend{}.generate(
                compilation.lowered.cir, compilation.cfg);

        const fs::path entry = normalize(entries.front());
        fs::path output_directory =
            options.out_dir ? *options.out_dir : entry.parent_path();
        if (produces_artifacts && options.output && emits.size() > 1)
            output_directory = *options.output;
        std::error_code directory_error;
        if (produces_artifacts && output_directory != "-")
            fs::create_directories(output_directory, directory_error);

        for (const EmitKind kind : emits)
        {
            switch (kind)
            {
            case EmitKind::Check:
                if (options.verbose)
                    out << "check passed: " << files.size() << " source file(s)\n";
                break;
            case EmitKind::Stats:
            {
                std::size_t token_count = 0;
                std::size_t node_count = 0;
                for (const ParsedFile &file : files)
                {
                    token_count += file.ast.tokens.size();
                    node_count += file.ast.nodeCount();
                }
                std::size_t cir_instruction_count = 0;
                for (const cir::Body &body : compilation.lowered.cir.bodies)
                    cir_instruction_count += body.insts.size();
                std::size_t air_blocks = 0;
                std::size_t air_instructions = 0;
                for (const air::CfgFunction &function : compilation.cfg.functions)
                {
                    air_blocks += function.blocks.size();
                    air_instructions += function.instructions.size();
                }
                const auto elapsed = std::chrono::duration_cast<
                    std::chrono::milliseconds>(
                    std::chrono::steady_clock::now() - start_time);
                out << "sources: " << files.size() << '\n'
                    << "tokens: " << token_count << '\n'
                    << "ast nodes: " << node_count << '\n'
                    << "cir bodies: "
                    << compilation.lowered.cir.bodies.size() << '\n'
                    << "cir instructions: " << cir_instruction_count << '\n'
                    << "air functions: "
                    << compilation.cfg.functions.size() << '\n'
                    << "air blocks: " << air_blocks << '\n'
                    << "air instructions: " << air_instructions << '\n'
                    << "c bytes: " << compilation.c_source.size() << '\n'
                    << "llvm bytes: " << compilation.llvm_ir.size() << '\n'
                    << "time ms: " << elapsed.count() << '\n';
                break;
            }
            case EmitKind::C:
            case EmitKind::LLVMIR:
            case EmitKind::Header:
            case EmitKind::Ast:
            case EmitKind::Cir:
            case EmitKind::Air:
            case EmitKind::Tokens:
            {
                std::ostringstream content;
                if (kind == EmitKind::C)
                    content << compilation.c_source;
                else if (kind == EmitKind::LLVMIR)
                    content << compilation.llvm_ir;
                else if (kind == EmitKind::Header)
                    content << compilation.c_header;
                else if (kind == EmitKind::Ast)
                {
                    for (const ParsedFile &file : files)
                    {
                        content << "; " << file.path.string() << '\n';
                        file.ast.dump(content);
                    }
                }
                else if (kind == EmitKind::Cir)
                    compilation.lowered.cir.dump(content);
                else if (kind == EmitKind::Air)
                    content << dumpCfg(compilation.cfg);
                else if (kind == EmitKind::Tokens)
                {
                    for (const ParsedFile &file : files)
                    {
                        content << "; " << file.path.string() << '\n';
                        for (std::size_t index = 0;
                             index < file.ast.tokens.size(); ++index)
                        {
                            content << index << ' '
                                    << token_tag_name(
                                           file.ast.tokens.tag(index))
                                    << " '"
                                    << file.ast.tokenText(
                                           static_cast<ast::Node::TIndex>(index))
                                    << "'\n";
                        }
                    }
                }

                fs::path output_path;
                if (options.output && emits.size() == 1 && !options.out_dir)
                    output_path = *options.output;
                else
                {
                    const std::string filename =
                        entry.stem().string() + extensionFor(kind);
                    output_path = output_directory / filename;
                }
                std::string write_error;
                if (!writeOutput(output_path, content.str(), out, write_error))
                {
                    err << "cora: " << write_error << '\n';
                    diagnostics.finish();
                    return 2;
                }
                if (options.verbose && output_path != "-")
                    out << "wrote " << output_path.string() << '\n';
                break;
            }
            }
        }

        if (options.emit_header &&
            std::find(emits.begin(), emits.end(), EmitKind::Header) == emits.end())
        {
            fs::path header_path = output_directory /
                                   (entry.stem().string() + ".h");
            if (options.output && *options.output != "-" &&
                emits.size() == 1 && !options.out_dir)
            {
                header_path = *options.output;
                header_path.replace_extension(".h");
            }
            std::string write_error;
            if (!writeOutput(header_path, compilation.c_header, out, write_error))
            {
                err << "cora: " << write_error << '\n';
                diagnostics.finish();
                return 2;
            }
            if (options.verbose && header_path != "-")
                out << "wrote " << header_path.string() << '\n';
        }

        diagnostics.finish();
        return 0;
    }

} // namespace cora::driver
