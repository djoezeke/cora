#include <Cora/AIR/AIR.h>
#include <Cora/AIR/CFG.h>
#include <Cora/CIR/CIR.h>
#include <Cora/CodeGen/CBackend.h>
#include <Cora/CodeGen/LLVMBackend.h>
#include <Cora/Driver/Driver.h>
#include <Cora/Driver/Manifest.h>
#include <Cora/Frontend/Lower.h>
#include <Cora/Lexer/TokenNames.h>
#include <Cora/Parser/Parser.h>
#include <Cora/Support/SourceManager.h>

#include <algorithm>
#include <argparse.h>
#include <chrono>
#include <cstddef>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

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
            std::vector<std::string> paths;
            std::vector<std::string> emits;
            std::optional<fs::path> output;
            std::optional<fs::path> out_dir;
            std::optional<fs::path> manifest;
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

        [[nodiscard]] std::string trim(std::string_view text)
        {
            std::size_t begin = 0;
            while (begin < text.size() &&
                   (text[begin] == ' ' || text[begin] == '\t' ||
                    text[begin] == '\r' || text[begin] == '\n'))
                ++begin;
            std::size_t end = text.size();
            while (end > begin &&
                   (text[end - 1] == ' ' || text[end - 1] == '\t' ||
                    text[end - 1] == '\r' || text[end - 1] == '\n'))
                --end;
            return std::string(text.substr(begin, end - begin));
        }

        [[nodiscard]] std::string unquote(std::string_view text)
        {
            std::string value = trim(text);
            if (value.size() >= 2 &&
                ((value.front() == '"' && value.back() == '"') ||
                 (value.front() == '\'' && value.back() == '\'')))
            {
                value = value.substr(1, value.size() - 2);
            }
            return value;
        }

        [[nodiscard]] fs::path normalize(const fs::path &path)
        {
            std::error_code code;
            fs::path absolute = fs::absolute(path, code);
            if (code)
                absolute = path;
            return absolute.lexically_normal();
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

        void printParseErrors(std::ostream &err, const core::SourceManager &sm,
                              const ParsedFile &file)
        {
            for (const ast::ParseError &error : file.ast.errors)
            {
                err << file.path.string();
                if (const auto location = sm.resolve_location(error.span))
                    err << ':' << location->line << ':' << location->column;
                err << ": error: " << error.message << '\n';
            }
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

                diag::DiagnosticEngine diagnostics;
                parser::Parser parser(sm, diagnostics);
                parser.parse(*file_id);
                ParsedFile parsed;
                parsed.path = path;
                parsed.ast = parser.take();
                if (!parsed.ast.errors.empty())
                {
                    std::ostringstream message;
                    printParseErrors(message, sm, parsed);
                    error = message.str();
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
                        std::string target = unquote(
                            parsed.ast.tokenText(
                                parsed.ast.mainToken(declaration)));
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
                            import_targets.push_back(
                                target.substr(0, final_scope));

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
                                fs::path library_root = manifest->root;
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

        void printDumpErrors(std::ostream &err, const Compilation &compilation)
        {
            for (const std::string &message : compilation.lowered.errors)
                err << message << '\n';
            for (const std::string &message : compilation.legacy_air.errors)
                err << message << '\n';
            for (const std::string &message : compilation.cfg.errors)
                err << message << '\n';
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
    } // namespace

    int Driver::run(int argc, const char *const *argv, std::ostream &out,
                    std::ostream &err) const
    {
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
        std::string error;
        if (!parseInputs(entries, manifest, files, sources, error))
        {
            err << error;
            if (!error.empty() && error.back() != '\n')
                err << '\n';
            return 1;
        }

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

        Compilation compilation;
        compilation.lowered = frontend::lower(units);
        if (!compilation.lowered.ok())
        {
            printDumpErrors(err, compilation);
            return 1;
        }

        compilation.legacy_air =
            air::SemanticAnalyzer{}.analyze(compilation.lowered.cir);
        if (!compilation.legacy_air.verified)
        {
            printDumpErrors(err, compilation);
            return 1;
        }

        compilation.cfg = air::lowerToCfg(compilation.lowered.cir);
        if (!compilation.cfg.verified)
        {
            printDumpErrors(err, compilation);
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
                return 2;
            }
            if (options.verbose && header_path != "-")
                out << "wrote " << header_path.string() << '\n';
        }

        return 0;
    }

} // namespace cora::driver
