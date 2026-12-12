/**
 * @file CompUnit.cpp
 * @brief Implements the Zig-style compilation unit: per-file front-end state,
 *        import closure construction, dependency ordering, incremental
 *        invalidation, and diagnostic routing.
 *
 * The unit is deliberately independent of the CLI. All user-visible failures
 * are reported through `diag::DiagnosticEngine` and are also retained on the
 * owning `CompUnit::File` so tools and tests can inspect them without an
 * emitter.
 */

#include <Cora/CIR/Lowering.h>
#include <Cora/CIR/Verifier.h>
#include <Cora/Core/DiagnosticEngine.h>
#include <Cora/Driver/CompUnit.h>
#include <Cora/Lexer/Lexer.h>
#include <Cora/Parser/Parser.h>

#include <algorithm>
#include <filesystem>
#include <functional>
#include <optional>
#include <sstream>
#include <unordered_set>
#include <utility>

namespace cora
{
    namespace
    {
        /**
         * @brief Returns the directory part of a normalized path.
         *
         * @param[in] path File path.
         * @return Parent directory, or an empty string for a bare file name.
         */
        [[nodiscard]] std::string directory_of(std::string_view path)
        {
            const std::filesystem::path fs_path(path);
            return fs_path.parent_path().generic_string();
        }

        /**
         * @brief Returns true when `path` is absolute on the host platform.
         *
         * @param[in] path Path to inspect.
         * @return True when the path is rooted.
         */
        [[nodiscard]] bool is_absolute_path(std::string_view path)
        {
            return std::filesystem::path(path).is_absolute();
        }

        /**
         * @brief Formats all parse errors for the legacy plain-text `error`
         *        channel.
         *
         * @param[in] ast Parsed AST.
         * @return Newline-terminated error summary.
         */
        [[nodiscard]] std::string describe_parse_errors(const ast::AST &ast)
        {
            std::ostringstream message;
            for (const ast::ParseError &parse_error : ast.errors)
            {
                message << parse_error.message << " at byte "
                        << parse_error.span.start_offset << '\n';
            }
            return message.str();
        }

        /**
         * @brief Builds a rich diagnostic from a parser diagnostic.
         *
         * @param[in] parse_error Parser-produced error record.
         * @return Materialized diagnostic with a primary source label.
         */
        [[nodiscard]] diag::Diagnostic
        make_parse_diagnostic(const ast::ParseError &parse_error)
        {
            diag::Diagnostic diagnostic(parse_error.severity,
                                        parse_error.message);
            diagnostic.set_span(parse_error.span);
            diagnostic.add_label(parse_error.span, {}, diag::LabelStyle::Primary);
            return diagnostic;
        }
    } // namespace

    const char *comp_unit_status_name(CompUnitStatus status) noexcept
    {
        switch (status)
        {
        case CompUnitStatus::Unloaded:
            return "unloaded";
        case CompUnitStatus::Loaded:
            return "loaded";
        case CompUnitStatus::Parsed:
            return "parsed";
        case CompUnitStatus::Lowered:
            return "lowered";
        case CompUnitStatus::Verified:
            return "verified";
        case CompUnitStatus::Failed:
            return "failed";
        }
        return "unknown";
    }

    CompUnit::CompUnit(std::shared_ptr<core::SourceManager> sources,
                       std::shared_ptr<support::InternPool> pool,
                       std::shared_ptr<diag::DiagnosticEngine> diagnostics,
                       Options options)
        : sources_(std::move(sources)), pool_(std::move(pool)),
          diagnostics_(std::move(diagnostics)), options_(options)
    {
        if (sources_ == nullptr)
        {
            sources_ = std::make_shared<core::SourceManager>();
        }
        if (pool_ == nullptr)
        {
            pool_ = std::make_shared<support::InternPool>();
        }
        if (diagnostics_ == nullptr)
        {
            diagnostics_ = std::make_shared<diag::DiagnosticEngine>();
        }
    }

    // =======================================================================
    // Modules
    // =======================================================================
    Module &CompUnit::add_module(std::string name, bool is_root)
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto found = module_index_.find(name);
        if (found != module_index_.end())
        {
            if (is_root)
            {
                found->second->set_root(true);
            }
            return *found->second;
        }

        auto module =
            std::make_unique<Module>(name, core::INVALID_FILE_ID, is_root);
        Module *raw = module.get();
        modules_.push_back(std::move(module));
        module_index_.emplace(std::move(name), raw);
        return *raw;
    }

    Module *CompUnit::find_module(std::string_view name) const
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto found = module_index_.find(std::string(name));
        return found == module_index_.end() ? nullptr : found->second;
    }

    Module *CompUnit::module_for(core::FileID file) const
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const File *state = find_unlocked(file);
        return state == nullptr ? nullptr : state->module;
    }

    std::vector<Module *> CompUnit::modules() const
    {
        std::lock_guard<std::mutex> lock(mutex_);
        std::vector<Module *> result;
        result.reserve(modules_.size());
        for (const auto &module : modules_)
        {
            result.push_back(module.get());
        }
        return result;
    }

    Module &CompUnit::default_module(bool is_root)
    {
        // Caller holds mutex_.
        const auto found = module_index_.find("root");
        if (found != module_index_.end())
        {
            if (is_root)
            {
                found->second->set_root(true);
            }
            return *found->second;
        }

        auto module = std::make_unique<Module>("root", core::INVALID_FILE_ID,
                                               is_root);
        Module *raw = module.get();
        modules_.push_back(std::move(module));
        module_index_.emplace("root", raw);
        return *raw;
    }

    // =======================================================================
    // File registration
    // =======================================================================
    core::FileID CompUnit::register_file(core::FileID id, bool is_root,
                                         Module *module)
    {
        // Caller holds mutex_.
        const auto found = files_.find(id);
        if (found != files_.end())
        {
            if (is_root)
            {
                found->second->is_root = true;
                if (found->second->module != nullptr)
                {
                    found->second->module->set_root(true);
                }
            }
            if (module != nullptr && found->second->module == nullptr)
            {
                found->second->module = module;
                module->add_file(id);
            }
            return id;
        }

        auto state = std::make_unique<File>();
        state->id = id;
        state->is_root = is_root;
        state->status = CompUnitStatus::Loaded;
        state->path = std::string(sources_->get_path(id));
        state->module = module == nullptr ? &default_module(is_root) : module;
        state->module->add_file(id);
        if (is_root)
        {
            state->module->set_root(true);
            state->module->set_root_file(id);
        }

        populate_file_metadata(*state);
        files_.emplace(id, std::move(state));
        order_.push_back(id);
        return id;
    }

    core::FileID CompUnit::add_virtual_file(std::string path,
                                            std::string content, bool is_root,
                                            Module *module)
    {
        const core::FileID id =
            sources_->add_virtual_file(std::move(path), std::move(content));
        if (id == core::INVALID_FILE_ID)
        {
            return core::INVALID_FILE_ID;
        }
        std::lock_guard<std::mutex> lock(mutex_);
        return register_file(id, is_root, module);
    }

    core::FileID CompUnit::add_file(std::string path, bool is_root,
                                    Module *module)
    {
        const core::FileID id = sources_->add_file(std::move(path));
        if (id == core::INVALID_FILE_ID)
        {
            return core::INVALID_FILE_ID;
        }
        std::lock_guard<std::mutex> lock(mutex_);
        return register_file(id, is_root, module);
    }

    void CompUnit::populate_file_metadata(File &file)
    {
        // Caller holds the file lock (or the file is still private).
        const core::SourceFile *source = sources_->get_file(file.id);
        if (source == nullptr)
        {
            file.stat = {};
            return;
        }

        file.stat.size = source->size();
        file.stat.hash = hash_source(source->content_view());
        file.stat.valid = true;
        file.stat.modified_ns = 0;

        const std::filesystem::path fs_path(file.path);
        if (!file.path.empty())
        {
            try
            {
                if (std::filesystem::exists(fs_path))
                {
                    const auto timestamp =
                        std::filesystem::last_write_time(fs_path);
                    file.stat.modified_ns = static_cast<std::uint64_t>(
                        timestamp.time_since_epoch().count());
                }
            }
            catch (const std::filesystem::filesystem_error &)
            {
                file.stat.modified_ns = 0;
            }
        }

        if (is_absolute_path(file.path))
        {
            file.path_info.root = Path::Root::fs_root;
            file.path_info.sub_path = file.path;
        }
        else
        {
            file.path_info.root = Path::Root::cwd;
            file.path_info.sub_path = file.path;
        }
    }

    bool CompUnit::update_file(core::FileID id, std::string content)
    {
        if (!sources_->update_file(id, std::move(content)))
        {
            return false;
        }
        invalidate(id);
        if (File *state = get(id); state != nullptr)
        {
            std::lock_guard<std::mutex> lock(state->mutex);
            populate_file_metadata(*state);
            if (options_.keep_source)
            {
                const core::SourceFile *source = sources_->get_file(id);
                state->source = source == nullptr ? std::string{}
                                                  : source->content();
            }
        }
        return true;
    }

    bool CompUnit::reload_file(core::FileID id)
    {
        File *state = get(id);
        if (state == nullptr)
        {
            return false;
        }
        std::string path;
        {
            std::lock_guard<std::mutex> lock(state->mutex);
            path = state->path;
        }
        const std::optional<std::string> content =
            core::SourceManager::read_file(path);
        if (!content)
        {
            return false;
        }
        return update_file(id, *content);
    }

    CompUnit::File *CompUnit::find_unlocked(core::FileID id) const
    {
        const auto found = files_.find(id);
        return found == files_.end() ? nullptr : found->second.get();
    }

    CompUnit::File *CompUnit::find_unlocked(std::string_view path) const
    {
        const std::string normalized =
            core::SourceManager::normalize_path(path);
        for (const core::FileID id : order_)
        {
            File *state = find_unlocked(id);
            if (state != nullptr && state->path == normalized)
            {
                return state;
            }
        }
        return nullptr;
    }

    CompUnit::File *CompUnit::get(core::FileID id)
    {
        std::lock_guard<std::mutex> lock(mutex_);
        return find_unlocked(id);
    }

    const CompUnit::File *CompUnit::get(core::FileID id) const
    {
        std::lock_guard<std::mutex> lock(mutex_);
        return find_unlocked(id);
    }

    CompUnit::File *CompUnit::get(std::string_view path)
    {
        std::lock_guard<std::mutex> lock(mutex_);
        return find_unlocked(path);
    }

    const CompUnit::File *CompUnit::get(std::string_view path) const
    {
        std::lock_guard<std::mutex> lock(mutex_);
        return find_unlocked(path);
    }

    std::vector<core::FileID> CompUnit::files() const
    {
        std::lock_guard<std::mutex> lock(mutex_);
        return order_;
    }

    std::vector<core::FileID> CompUnit::roots() const
    {
        std::lock_guard<std::mutex> lock(mutex_);
        std::vector<core::FileID> result;
        for (const core::FileID id : order_)
        {
            const File *state = find_unlocked(id);
            if (state != nullptr && state->is_root)
            {
                result.push_back(id);
            }
        }
        return result;
    }

    std::size_t CompUnit::size() const
    {
        std::lock_guard<std::mutex> lock(mutex_);
        return order_.size();
    }

    // =======================================================================
    // Parsing
    // =======================================================================
    void CompUnit::clear_file_for_parse(File &file)
    {
        // Caller holds the file lock.
        if (!file.cir.empty())
        {
            file.prev_cir = std::move(file.cir);
        }
        file.cir.clear();
        file.tree.clear();
        file.imports.clear();
        file.import_names.clear();
        file.import_requests.clear();
        file.dependencies.clear();
        file.diagnostics.clear();
        file.error.clear();
    }

    std::uint64_t CompUnit::hash_source(std::string_view text)
    {
        // FNV-1a: stable across platforms and cheap enough to run per parse.
        std::uint64_t hash = 1469598103934665603ull;
        for (const char ch : text)
        {
            hash ^= static_cast<unsigned char>(ch);
            hash *= 1099511628211ull;
        }
        return hash;
    }

    void CompUnit::report_locked(File &file, diag::Diagnostic diagnostic)
    {
        // Caller holds the file lock.
        if (options_.record_diagnostics)
        {
            file.diagnostics.push_back(diagnostic);
        }
        if (diagnostics_ != nullptr)
        {
            diagnostics_->report(std::move(diagnostic));
        }
    }

    void CompUnit::report(core::FileID id, diag::Diagnostic diagnostic)
    {
        File *state = get(id);
        if (state == nullptr)
        {
            if (diagnostics_ != nullptr)
            {
                diagnostics_->report(std::move(diagnostic));
            }
            return;
        }
        std::lock_guard<std::mutex> lock(state->mutex);
        report_locked(*state, std::move(diagnostic));
    }

    void CompUnit::report_parse_errors(File &file, std::string &error)
    {
        // Caller holds the file lock.
        error = describe_parse_errors(file.tree);
        for (const ast::ParseError &parse_error : file.tree.errors)
        {
            report_locked(file, make_parse_diagnostic(parse_error));
        }
        if (!file.tree.errors.empty())
        {
            file.error = file.tree.errors.front().message;
        }
    }

    bool CompUnit::parse_file(core::FileID id, std::string &error)
    {
        error.clear();
        File *state = get(id);
        if (state == nullptr)
        {
            error = "unknown source file";
            return false;
        }

        std::lock_guard<std::mutex> lock(state->mutex);
        if (!state->dirty &&
            (state->status == CompUnitStatus::Parsed ||
             state->status == CompUnitStatus::Lowered ||
             state->status == CompUnitStatus::Verified))
        {
            return true;
        }
        if (state->status == CompUnitStatus::Failed && !state->dirty)
        {
            error = state->error.empty() ? "source file failed to parse"
                                         : state->error;
            return false;
        }

        const core::SourceFile *source_file = sources_->get_file(id);
        if (source_file == nullptr)
        {
            state->status = CompUnitStatus::Failed;
            state->error = "source file is not registered with the source manager";
            diag::Diagnostic diagnostic(diag::Severity::Error, state->error);
            report_locked(*state, std::move(diagnostic));
            error = state->error;
            return false;
        }

        clear_file_for_parse(*state);
        if (options_.keep_source)
        {
            state->source = source_file->content();
        }
        state->tree.clear();
        state->tree.file_id = id;
        state->tree.source = source_file->content();
        state->tree.tokens = lexer::Lexer(state->tree.source).lex();

        parser::Parser parser(state->tree);
        (void)parser.parse();

        populate_file_metadata(*state);
        if (state->tree.hasErrors())
        {
            state->status = CompUnitStatus::Failed;
            state->dirty = false;
            report_parse_errors(*state, error);
            return false;
        }

        state->import_names.clear();
        state->import_requests.clear();
        if (state->tree.root != ast::AST::NNull &&
            state->tree.tag(state->tree.root) == ast::Node::Tag::Root)
        {
            const auto &root = state->tree.data(state->tree.root);
            const ast::IndexList declarations = state->tree.extra(
                root.extra_data.at, root.extra_data.count);
            for (const ast::Node::NIndex declaration : declarations)
            {
                if (state->tree.tag(declaration) !=
                    ast::Node::Tag::ImportDecl)
                {
                    continue;
                }

                const ast::Node::TIndex token =
                    state->tree.mainToken(declaration);
                const std::string_view text = state->tree.tokenText(token);
                if (text.empty())
                {
                    continue;
                }

                File::ImportRequest request;
                request.span = state->tree.tokenSpan(token);
                if (text.front() == '"')
                {
                    const parser::ImportSpec spec =
                        parser::parseImportSpec(text);
                    if (!spec.valid)
                    {
                        continue;
                    }
                    request.module = spec.module;
                    request.symbols = spec.symbols;
                }
                else
                {
                    const ast::Node::Data &decl_data =
                        state->tree.data(declaration);
                    const ast::IndexList path = state->tree.extra(
                        decl_data.extra_data.at, decl_data.extra_data.count);
                    if (path.size() >= 2)
                    {
                        std::string module;
                        for (std::size_t part = 0; part + 1 < path.size();
                             ++part)
                        {
                            if (!module.empty())
                            {
                                module += "::";
                            }
                            module += state->tree.tokenText(path[part]);
                        }
                        request.module = std::move(module);
                        request.symbols.emplace_back(
                            state->tree.tokenText(path[path.size() - 1]));
                    }
                    else if (path.size() == 1)
                    {
                        request.module.assign(state->tree.tokenText(path[0]));
                    }
                    else
                    {
                        request.module.assign(text);
                    }
                }

                state->import_names.push_back(request.module);
                state->import_requests.push_back(std::move(request));
            }
        }

        state->status = CompUnitStatus::Parsed;
        state->dirty = false;
        state->error.clear();
        ++state->revision;
        return true;
    }

    // =======================================================================
    // Import resolution
    // =======================================================================
    std::vector<core::FileID> CompUnit::resolve_imports(core::FileID id,
                                                        std::string &error)
    {
        error.clear();
        File *state = get(id);
        if (state == nullptr)
        {
            error = "unknown source file";
            return {};
        }

        std::vector<File::ImportRequest> requests;
        std::vector<std::string> names;
        std::string importer_path;
        Module *owning_module = nullptr;
        {
            std::lock_guard<std::mutex> lock(state->mutex);
            requests = state->import_requests;
            names = state->import_names;
            importer_path = state->path;
            owning_module = state->module;
        }

        if (requests.empty() && !names.empty())
        {
            requests.reserve(names.size());
            for (const std::string &name : names)
            {
                requests.push_back(File::ImportRequest{name, {}});
            }
        }

        if (owning_module == nullptr)
        {
            owning_module = &add_module("root");
        }

        const std::string importer_dir = directory_of(importer_path);
        std::vector<core::FileID> resolved;
        resolved.reserve(requests.size());

        for (const File::ImportRequest &request : requests)
        {
            core::FileID dependency = core::INVALID_FILE_ID;
            Module *target_module = owning_module;

            if (Module *mapped = owning_module->find_import(request.module);
                mapped != nullptr)
            {
                target_module = mapped;
                if (mapped->root_file() != core::INVALID_FILE_ID)
                {
                    dependency = mapped->root_file();
                }
                else if (!mapped->files().empty())
                {
                    dependency = mapped->files().front();
                }
            }
            else
            {
                const std::vector<std::string> candidates =
                    owning_module->import_candidates(request.module,
                                                     importer_dir);
                for (const std::string &candidate : candidates)
                {
                    const std::optional<core::FileID> existing =
                        sources_->get_file_id(candidate);
                    if (existing.has_value())
                    {
                        dependency = *existing;
                        break;
                    }
                    const core::FileID loaded = sources_->add_file(candidate);
                    if (loaded != core::INVALID_FILE_ID)
                    {
                        dependency = loaded;
                        break;
                    }
                }

                if (dependency == core::INVALID_FILE_ID)
                {
                    std::ostringstream message;
                    message << "cannot resolve import \"" << request.module
                            << "\" from " << importer_path;
                    if (!error.empty())
                    {
                        error += '\n';
                    }
                    error += message.str();

                    diag::Diagnostic diagnostic(diag::Severity::Error,
                                                message.str());
                    diagnostic.set_span(request.span);
                    diagnostic.add_label(
                        request.span, "imported module was not found",
                        diag::LabelStyle::Primary);
                    if (!candidates.empty())
                    {
                        diagnostic.add_note("searched for: " + candidates.front());
                    }
                    const auto &search = owning_module->search_dirs();
                    for (const std::string &directory : search)
                    {
                        diagnostic.add_note("search directory: " + directory);
                    }
                    diagnostic.add_hint(
                        "add the file or pass an additional search path");
                    {
                        std::lock_guard<std::mutex> lock(state->mutex);
                        report_locked(*state, std::move(diagnostic));
                    }
                    continue;
                }
            }

            if (dependency == core::INVALID_FILE_ID)
            {
                std::ostringstream message;
                message << "module \"" << request.module
                        << "\" has no root source file";
                if (!error.empty())
                {
                    error += '\n';
                }
                error += message.str();

                diag::Diagnostic diagnostic(diag::Severity::Error,
                                            message.str());
                diagnostic.set_span(request.span);
                diagnostic.add_label(request.span, "module imported here",
                                     diag::LabelStyle::Primary);
                {
                    std::lock_guard<std::mutex> lock(state->mutex);
                    report_locked(*state, std::move(diagnostic));
                }
                continue;
            }

            {
                std::lock_guard<std::mutex> lock(mutex_);
                register_file(dependency, false, target_module);
            }
            pool_->add_dependency(id, dependency,
                                  support::DependencyKind::Import,
                                  pool_->intern_string(request.module));
            resolved.push_back(dependency);
        }

        {
            std::lock_guard<std::mutex> lock(state->mutex);
            state->imports = resolved;
        }
        return resolved;
    }

    // =======================================================================
    // Lowering
    // =======================================================================
    bool CompUnit::lower_file(core::FileID id, std::string &error)
    {
        error.clear();
        File *state = get(id);
        if (state == nullptr)
        {
            error = "unknown source file";
            return false;
        }

        CompUnitStatus current = CompUnitStatus::Unloaded;
        {
            std::lock_guard<std::mutex> lock(state->mutex);
            if (!state->dirty && state->status == CompUnitStatus::Verified)
            {
                return true;
            }
            if (state->status == CompUnitStatus::Failed)
            {
                error = state->error.empty() ? "source file failed to parse"
                                             : state->error;
                return false;
            }
            current = state->status;
        }

        if (current == CompUnitStatus::Unloaded ||
            current == CompUnitStatus::Loaded)
        {
            if (!parse_file(id, error))
            {
                return false;
            }
        }

        std::lock_guard<std::mutex> lock(state->mutex);
        if (!state->dirty && state->status == CompUnitStatus::Verified)
        {
            return true;
        }
        if (state->status == CompUnitStatus::Failed)
        {
            error = state->error.empty() ? "source file failed to parse"
                                         : state->error;
            return false;
        }

        cir::CIR lowered;
        try
        {
            cir::Lowerer lowerer(state->tree, lowered, pool_.get());
            lowerer.lower();
            lowered.set_source_file(id, state->path);
        }
        catch (const cir::LoweringError &lowering_error)
        {
            state->status = CompUnitStatus::Failed;
            state->error = lowering_error.what();
            diag::Diagnostic diagnostic(diag::Severity::Error, state->error);
            const core::SourceSpan span = state->tree.span(state->tree.root);
            diagnostic.set_span(span);
            if (span.is_valid())
            {
                diagnostic.add_label(span, "while lowering this declaration",
                                     diag::LabelStyle::Primary);
            }
            report_locked(*state, std::move(diagnostic));
            error = state->error;
            return false;
        }
        catch (const std::exception &exception)
        {
            state->status = CompUnitStatus::Failed;
            state->error = exception.what();
            diag::Diagnostic diagnostic(diag::Severity::Error, state->error);
            const core::SourceSpan span = state->tree.span(state->tree.root);
            diagnostic.set_span(span);
            if (span.is_valid())
            {
                diagnostic.add_label(span, "while lowering this declaration",
                                     diag::LabelStyle::Primary);
            }
            report_locked(*state, std::move(diagnostic));
            error = state->error;
            return false;
        }

        if (options_.verify)
        {
            std::string verify_error;
            if (!cir::Verifier::verify(lowered, verify_error))
            {
                state->status = CompUnitStatus::Failed;
                state->error = verify_error;
                diag::Diagnostic diagnostic(diag::Severity::Error,
                                            verify_error);
                const core::SourceSpan span =
                    state->tree.span(state->tree.root);
                diagnostic.set_span(span);
                if (span.is_valid())
                {
                    diagnostic.add_label(span, "CIR verification failed here",
                                         diag::LabelStyle::Primary);
                }
                report_locked(*state, std::move(diagnostic));
                error = state->error;
                return false;
            }
        }

        std::unordered_set<support::SymbolId> symbols;
        for (std::size_t index = 0; index < lowered.size(); ++index)
        {
            const cir::InstRef ref =
                cir::InstRef::make(static_cast<std::uint32_t>(index));
            const cir::Inst::Tag tag = lowered.tag(ref);
            if (tag == cir::Inst::Tag::symbol)
            {
                const std::string_view name = lowered.null_terminated_string(
                    static_cast<std::uint32_t>(lowered.data_of(ref)));
                symbols.insert(pool_->intern_symbol(name));
            }
            else if (tag == cir::Inst::Tag::symbol_ref)
            {
                const std::uint32_t start =
                    static_cast<std::uint32_t>(lowered.data_of(ref));
                if (start + 1 < lowered.extra.size())
                {
                    symbols.insert(lowered.extra[start + 1]);
                }
            }
        }
        for (const File::ImportRequest &request : state->import_requests)
        {
            for (const std::string &name : request.symbols)
            {
                symbols.insert(pool_->intern_symbol(name));
            }
        }
        state->dependencies.assign(symbols.begin(), symbols.end());
        std::sort(state->dependencies.begin(), state->dependencies.end());

        state->cir = std::move(lowered);
        state->status = options_.verify ? CompUnitStatus::Verified
                                        : CompUnitStatus::Lowered;
        state->error.clear();
        state->dirty = false;
        ++state->revision;

        if (!options_.keep_ast)
        {
            state->tree.clear();
        }
        return true;
    }

    // =======================================================================
    // Compilation
    // =======================================================================
    bool CompUnit::parse_import_closure(core::FileID root,
                                        std::vector<core::FileID> &order,
                                        std::string &error)
    {
        order.clear();
        std::vector<core::FileID> stack{root};
        std::vector<core::FileID> visited;
        std::unordered_set<core::FileID> seen;

        while (!stack.empty())
        {
            const core::FileID current = stack.back();
            stack.pop_back();
            if (!seen.insert(current).second)
            {
                continue;
            }
            visited.push_back(current);

            std::string parse_error;
            if (!parse_file(current, parse_error))
            {
                if (error.empty())
                {
                    error = parse_error;
                }
                File *state = get(current);
                if (state != nullptr)
                {
                    std::lock_guard<std::mutex> lock(state->mutex);
                    if (state->status != CompUnitStatus::Failed)
                    {
                        state->status = CompUnitStatus::Failed;
                    }
                    if (state->error.empty())
                    {
                        state->error = parse_error;
                    }
                }
                continue;
            }

            std::string import_error;
            const std::vector<core::FileID> imports =
                resolve_imports(current, import_error);
            if (!import_error.empty())
            {
                if (error.empty())
                {
                    error = import_error;
                }
                File *state = get(current);
                if (state != nullptr)
                {
                    std::lock_guard<std::mutex> lock(state->mutex);
                    state->status = CompUnitStatus::Failed;
                    state->error = import_error;
                    state->dirty = false;
                }
                continue;
            }

            for (core::FileID dependency : imports)
            {
                if (seen.count(dependency) == 0)
                {
                    stack.push_back(dependency);
                }
            }
        }

        if (!error.empty())
        {
            return false;
        }

        // The closure is known; order it dependency-first.
        order = topological_order(visited);
        return true;
    }

    bool CompUnit::compile_file(core::FileID id, std::string &error)
    {
        error.clear();
        std::vector<core::FileID> closure;
        if (!parse_import_closure(id, closure, error))
        {
            return false;
        }

        std::vector<core::FileID> cycle;
        if (has_cycle(&cycle))
        {
            std::ostringstream message;
            message << "import cycle detected:";
            for (std::size_t index = 0; index < cycle.size(); ++index)
            {
                const File *state = get(cycle[index]);
                message << (index == 0 ? " " : " -> ")
                        << (state == nullptr ? std::string("<unknown>")
                                             : state->path);
            }
            error = message.str();
            diag::Diagnostic diagnostic(diag::Severity::Error, error);
            const File *state = get(id);
            if (state != nullptr)
            {
                std::lock_guard<std::mutex> lock(state->mutex);
                if (state->tree.root != ast::AST::NNull)
                {
                    diagnostic.set_span(state->tree.span(state->tree.root));
                }
                report_locked(*const_cast<File *>(state), std::move(diagnostic));
            }
            return false;
        }

        const std::vector<core::FileID> order = topological_order(closure);
        for (const core::FileID file_id : order)
        {
            std::string lower_error;
            if (!lower_file(file_id, lower_error))
            {
                if (error.empty())
                {
                    error = lower_error;
                }
                return false;
            }
        }
        return true;
    }

    bool CompUnit::compile_all(std::string &error)
    {
        error.clear();
        std::vector<core::FileID> starts = roots();
        if (starts.empty())
        {
            return order_.empty();
        }

        for (const core::FileID id : starts)
        {
            std::string compile_error;
            if (!compile_file(id, compile_error))
            {
                if (error.empty())
                {
                    error = compile_error;
                }
            }
        }
        return error.empty() && all_ok();
    }

    // =======================================================================
    // Invalidation and ordering
    // =======================================================================
    void CompUnit::invalidate(core::FileID id)
    {
        std::vector<core::FileID> affected;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (find_unlocked(id) == nullptr)
            {
                return;
            }

            std::unordered_set<core::FileID> seen;
            std::vector<core::FileID> queue{id};
            seen.insert(id);
            while (!queue.empty())
            {
                const core::FileID current = queue.back();
                queue.pop_back();
                affected.push_back(current);
                for (const core::FileID candidate : order_)
                {
                    if (seen.count(candidate) != 0)
                    {
                        continue;
                    }
                    File *state = find_unlocked(candidate);
                    if (state == nullptr)
                    {
                        continue;
                    }
                    std::lock_guard<std::mutex> state_lock(state->mutex);
                    if (std::find(state->imports.begin(), state->imports.end(),
                                  current) != state->imports.end())
                    {
                        seen.insert(candidate);
                        queue.push_back(candidate);
                    }
                }
            }
        }

        for (const core::FileID file_id : affected)
        {
            File *state = get(file_id);
            if (state == nullptr)
            {
                continue;
            }
            std::lock_guard<std::mutex> lock(state->mutex);
            state->dirty = true;
            if (!state->cir.empty())
            {
                state->prev_cir = std::move(state->cir);
            }
            state->cir.clear();
            state->diagnostics.clear();
            state->error.clear();
            if (file_id == id)
            {
                state->tree.clear();
                state->imports.clear();
                state->import_names.clear();
                state->import_requests.clear();
                state->dependencies.clear();
                state->status = CompUnitStatus::Loaded;
            }
            else if (state->status == CompUnitStatus::Verified ||
                     state->status == CompUnitStatus::Lowered)
            {
                state->status = CompUnitStatus::Parsed;
            }
        }
    }

    std::vector<core::FileID>
    CompUnit::topological_order(const std::vector<core::FileID> &roots) const
    {
        std::lock_guard<std::mutex> lock(mutex_);

        std::vector<core::FileID> result;
        std::unordered_set<core::FileID> visited;
        std::unordered_set<core::FileID> active;
        std::function<void(core::FileID)> visit = [&](core::FileID id)
        {
            if (visited.count(id) != 0 || active.count(id) != 0)
            {
                return;
            }
            File *state = find_unlocked(id);
            if (state == nullptr)
            {
                return;
            }
            active.insert(id);
            std::vector<core::FileID> dependencies;
            {
                std::lock_guard<std::mutex> state_lock(state->mutex);
                dependencies = state->imports;
            }
            for (const core::FileID dependency : dependencies)
            {
                visit(dependency);
            }
            active.erase(id);
            visited.insert(id);
            result.push_back(id);
        };

        std::vector<core::FileID> starts = roots;
        if (starts.empty())
        {
            for (const core::FileID id : order_)
            {
                const File *state = find_unlocked(id);
                if (state != nullptr && state->is_root)
                {
                    starts.push_back(id);
                }
            }
            if (starts.empty())
            {
                starts = order_;
            }
        }
        for (const core::FileID id : starts)
        {
            visit(id);
        }
        return result;
    }

    bool CompUnit::has_cycle(std::vector<core::FileID> *cycle) const
    {
        std::lock_guard<std::mutex> lock(mutex_);
        std::unordered_map<core::FileID, std::uint8_t> color;
        std::vector<core::FileID> stack;

        std::function<bool(core::FileID)> visit = [&](core::FileID id) -> bool
        {
            color[id] = 1;
            stack.push_back(id);
            File *state = find_unlocked(id);
            if (state != nullptr)
            {
                std::vector<core::FileID> dependencies;
                {
                    std::lock_guard<std::mutex> state_lock(state->mutex);
                    dependencies = state->imports;
                }
                for (const core::FileID dependency : dependencies)
                {
                    const std::uint8_t mark = color[dependency];
                    if (mark == 1)
                    {
                        if (cycle != nullptr)
                        {
                            cycle->clear();
                            const auto start = std::find(stack.begin(),
                                                         stack.end(),
                                                         dependency);
                            cycle->assign(start, stack.end());
                            cycle->push_back(dependency);
                        }
                        return true;
                    }
                    if (mark == 0 && visit(dependency))
                    {
                        return true;
                    }
                }
            }
            color[id] = 2;
            stack.pop_back();
            return false;
        };

        for (const core::FileID id : order_)
        {
            if (color[id] == 0 && visit(id))
            {
                return true;
            }
        }
        return false;
    }

    bool CompUnit::all_ok() const
    {
        std::lock_guard<std::mutex> lock(mutex_);
        bool has_root = false;
        for (const core::FileID id : order_)
        {
            const File *state = find_unlocked(id);
            if (state == nullptr)
            {
                continue;
            }
            if (state->status == CompUnitStatus::Failed)
            {
                return false;
            }
            if (state->is_root)
            {
                has_root = true;
                if (state->status != CompUnitStatus::Verified)
                {
                    return false;
                }
            }
        }
        return has_root || order_.empty();
    }

    void CompUnit::clear()
    {
        std::lock_guard<std::mutex> lock(mutex_);
        files_.clear();
        order_.clear();
        modules_.clear();
        module_index_.clear();
    }

} // namespace cora
