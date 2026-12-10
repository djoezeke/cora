/**
 * @file Unit.cpp
 * @brief Implements file registration, phase transitions, import resolution,
 *        invalidation, and dependency ordering for the legacy unit model.
 *
 * Import spellings are expanded to relative paths and searched relative to
 * the importer first. Parse and lower phases copy the file's AST/CIR under
 * `FileState::mutex`, release the lock for the expensive work, then publish
 * results and diagnostics under the lock again.
 */

#include <Cora/Driver/Unit.h>

#include <Cora/CIR/Lowering.h>
#include <Cora/CIR/Verifier.h>
#include <Cora/Lexer/Lexer.h>
#include <Cora/Parser/Parser.h>
#include <Cora/Support/ImportSyntax.h>

#include <algorithm>
#include <filesystem>
#include <functional>
#include <sstream>
#include <unordered_set>
#include <utility>

namespace cora::driver
{

    const char *unit_status_name(UnitStatus status) noexcept
    {
        switch (status)
        {
        case UnitStatus::Unloaded:
            return "unloaded";
        case UnitStatus::Loaded:
            return "loaded";
        case UnitStatus::Parsed:
            return "parsed";
        case UnitStatus::Lowered:
            return "lowered";
        case UnitStatus::Verified:
            return "verified";
        case UnitStatus::Failed:
            return "failed";
        }
        return "unknown";
    }

    namespace
    {
        /**
         * @brief Returns true when `text` ends with `suffix`.
         *
         * @param[in] text Text to inspect.
         * @param[in] suffix Suffix to match.
         * @return True on a suffix match.
         */
        [[nodiscard]] bool has_suffix(std::string_view text,
                                      std::string_view suffix) noexcept
        {
            return text.size() >= suffix.size() &&
                   text.substr(text.size() - suffix.size()) == suffix;
        }

        /**
         * @brief Translates an import module name into a relative path.
         *
         * `std::io` becomes `std/io.cora`; an existing `.cora` suffix is
         * preserved.
         *
         * @param[in] module Module spelling.
         * @return Relative path with forward slashes.
         */
        [[nodiscard]] std::string module_to_path(std::string_view module)
        {
            std::string path;
            path.reserve(module.size() + 5);
            for (std::size_t index = 0; index < module.size(); ++index)
            {
                if (module[index] == ':' && index + 1 < module.size() &&
                    module[index + 1] == ':')
                {
                    path.push_back('/');
                    ++index;
                }
                else
                {
                    path.push_back(module[index]);
                }
            }
            if (!has_suffix(path, ".cora"))
            {
                path += ".cora";
            }
            return path;
        }

        /**
         * @brief Returns the parent directory of a path with generic separators.
         *
         * @param[in] path Filesystem path.
         * @return Parent directory, or an empty string for a bare file name.
         */
        [[nodiscard]] std::string directory_of(std::string_view path)
        {
            const std::filesystem::path fs_path(path);
            return fs_path.parent_path().generic_string();
        }

        /**
         * @brief Joins a directory and a relative path.
         *
         * @param[in] directory Base directory; empty returns `relative`.
         * @param[in] relative Path to append.
         * @return Joined path with generic separators.
         */
        [[nodiscard]] std::string join_path(std::string_view directory,
                                            std::string_view relative)
        {
            if (directory.empty())
            {
                return std::string(relative);
            }
            std::filesystem::path result(directory);
            result /= std::filesystem::path(relative);
            return result.generic_string();
        }

        /**
         * @brief Formats every AST parse error as line-oriented text.
         *
         * @param[in] ast Tree whose `errors` are rendered.
         * @return One `"message at byte N"` line per error, or an empty string.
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
    } // namespace

    Unit::Unit(std::shared_ptr<core::SourceManager> sources,
               std::shared_ptr<support::InternPool> pool)
        : sources_(std::move(sources)), pool_(std::move(pool))
    {
        if (sources_ == nullptr)
        {
            sources_ = std::make_shared<core::SourceManager>();
        }
        if (pool_ == nullptr)
        {
            pool_ = std::make_shared<support::InternPool>();
        }
    }

    core::FileID Unit::register_file(core::FileID id, bool is_root)
    {
        // Caller holds mutex_.
        auto found = files_.find(id);
        if (found != files_.end())
        {
            if (is_root)
            {
                found->second->is_root = true;
            }
            return id;
        }
        auto state = std::make_unique<FileState>();
        state->id = id;
        state->is_root = is_root;
        state->status = UnitStatus::Loaded;
        const std::string_view path = sources_->get_path(id);
        state->path = std::string(path);
        files_.emplace(id, std::move(state));
        order_.push_back(id);
        return id;
    }

    core::FileID Unit::add_virtual_file(std::string path, std::string content,
                                        bool is_root)
    {
        const core::FileID id =
            sources_->add_virtual_file(std::move(path), std::move(content));
        if (id == core::INVALID_FILE_ID)
        {
            return core::INVALID_FILE_ID;
        }
        std::lock_guard<std::mutex> lock(mutex_);
        return register_file(id, is_root);
    }

    core::FileID Unit::add_file(std::string path, bool is_root)
    {
        const core::FileID id = sources_->add_file(std::move(path));
        if (id == core::INVALID_FILE_ID)
        {
            return core::INVALID_FILE_ID;
        }
        std::lock_guard<std::mutex> lock(mutex_);
        return register_file(id, is_root);
    }

    FileState *Unit::find_unlocked(core::FileID id) const
    {
        const auto found = files_.find(id);
        return found == files_.end() ? nullptr : found->second.get();
    }

    FileState *Unit::find_unlocked(std::string_view path) const
    {
        const std::string normalized =
            core::SourceManager::normalize_path(path);
        for (const core::FileID id : order_)
        {
            FileState *state = find_unlocked(id);
            if (state != nullptr && state->path == normalized)
            {
                return state;
            }
        }
        return nullptr;
    }

    FileState *Unit::get(core::FileID id)
    {
        std::lock_guard<std::mutex> lock(mutex_);
        return find_unlocked(id);
    }

    const FileState *Unit::get(core::FileID id) const
    {
        std::lock_guard<std::mutex> lock(mutex_);
        return find_unlocked(id);
    }

    FileState *Unit::get(std::string_view path)
    {
        std::lock_guard<std::mutex> lock(mutex_);
        return find_unlocked(path);
    }

    std::vector<core::FileID> Unit::files() const
    {
        std::lock_guard<std::mutex> lock(mutex_);
        return order_;
    }

    std::vector<core::FileID> Unit::roots() const
    {
        std::lock_guard<std::mutex> lock(mutex_);
        std::vector<core::FileID> result;
        for (const core::FileID id : order_)
        {
            const FileState *state = find_unlocked(id);
            if (state != nullptr && state->is_root)
            {
                result.push_back(id);
            }
        }
        return result;
    }

    std::size_t Unit::size() const
    {
        std::lock_guard<std::mutex> lock(mutex_);
        return order_.size();
    }

    bool Unit::parse_file(core::FileID id, std::string &error)
    {
        error.clear();
        FileState *state = get(id);
        if (state == nullptr)
        {
            error = "unknown source file";
            return false;
        }

        std::lock_guard<std::mutex> state_lock(state->mutex);
        if (!state->dirty && (state->status == UnitStatus::Parsed ||
                              state->status == UnitStatus::Lowered ||
                              state->status == UnitStatus::Verified))
        {
            return true;
        }

        const core::SourceFile *file = sources_->get_file(id);
        if (file == nullptr)
        {
            state->status = UnitStatus::Failed;
            state->error = "source file is not registered with the source manager";
            error = state->error;
            return false;
        }

        state->ast.clear();
        state->ast.file_id = id;
        state->ast.source.assign(file->content());
        state->ast.tokens = lexer::Lexer(state->ast.source).lex();
        parser::Parser parser(state->ast);
        (void)parser.parse();

        state->diagnostics.clear();
        if (state->ast.hasErrors())
        {
            state->status = UnitStatus::Failed;
            state->error = describe_parse_errors(state->ast);
            for (const ast::ParseError &parse_error : state->ast.errors)
            {
                state->diagnostics.push_back(parse_error.message);
            }
            error = state->error;
            return false;
        }

        state->import_names.clear();
        if (state->ast.root != ast::AST::NNull &&
            state->ast.tag(state->ast.root) == ast::Node::Tag::Root)
        {
            const auto &root = state->ast.data(state->ast.root);
            const ast::IndexList declarations =
                state->ast.extra(root.extra_data.at, root.extra_data.count);
            for (const ast::Node::NIndex declaration : declarations)
            {
                if (state->ast.tag(declaration) !=
                    ast::Node::Tag::ImportDecl)
                {
                    continue;
                }
                const std::string_view text =
                    state->ast.tokenText(state->ast.mainToken(declaration));
                if (text.empty())
                {
                    continue;
                }
                if (text.front() == '"')
                {
                    const support::ImportSpec spec =
                        support::parse_import_spec(text);
                    if (spec.valid)
                    {
                        state->import_names.push_back(spec.module);
                        continue;
                    }
                }
                state->import_names.emplace_back(text);
            }
        }

        state->status = UnitStatus::Parsed;
        state->error.clear();
        state->dirty = false;
        ++state->revision;
        return true;
    }

    bool Unit::lower_file(core::FileID id, std::string &error)
    {
        error.clear();
        FileState *state = get(id);
        if (state == nullptr)
        {
            error = "unknown source file";
            return false;
        }

        UnitStatus current = UnitStatus::Unloaded;
        {
            std::lock_guard<std::mutex> lock(state->mutex);
            if (!state->dirty && state->status == UnitStatus::Verified)
            {
                return true;
            }
            if (state->status == UnitStatus::Failed)
            {
                error = state->error.empty() ? "source file failed to parse"
                                             : state->error;
                return false;
            }
            current = state->status;
        }
        if (current == UnitStatus::Unloaded || current == UnitStatus::Loaded)
        {
            // parse_file takes the state lock itself, so do it outside ours.
            if (!parse_file(id, error))
            {
                return false;
            }
        }

        std::lock_guard<std::mutex> state_lock(state->mutex);
        if (!state->dirty && state->status == UnitStatus::Verified)
        {
            return true;
        }
        if (state->status == UnitStatus::Failed)
        {
            error = state->error.empty() ? "source file failed to parse"
                                         : state->error;
            return false;
        }

        cir::CIR lowered;
        try
        {
            cir::Lowerer lowerer(state->ast, lowered, pool_.get());
            lowerer.lower();
            lowered.set_source_file(id, state->path);
        }
        catch (const cir::LoweringError &lowering_error)
        {
            state->status = UnitStatus::Failed;
            state->error = lowering_error.what();
            state->diagnostics.push_back(state->error);
            error = state->error;
            return false;
        }
        catch (const std::exception &exception)
        {
            state->status = UnitStatus::Failed;
            state->error = exception.what();
            state->diagnostics.push_back(state->error);
            error = state->error;
            return false;
        }

        std::string verify_error;
        if (!cir::Verifier::verify(lowered, verify_error))
        {
            state->status = UnitStatus::Failed;
            state->error = verify_error;
            state->diagnostics.push_back(verify_error);
            error = state->error;
            return false;
        }

        // Collect symbol-level dependencies referenced by the lowered body.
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
        state->dependencies.assign(symbols.begin(), symbols.end());
        std::sort(state->dependencies.begin(), state->dependencies.end());

        state->cir = std::move(lowered);
        state->status = UnitStatus::Verified;
        state->error.clear();
        state->dirty = false;
        ++state->revision;
        return true;
    }

    bool Unit::compile_file(core::FileID id, std::string &error)
    {
        if (!parse_file(id, error))
        {
            return false;
        }
        std::string import_error;
        (void)resolve_imports(id, import_error);
        if (!import_error.empty())
        {
            error = import_error;
            FileState *state = get(id);
            if (state != nullptr)
            {
                std::lock_guard<std::mutex> lock(state->mutex);
                state->status = UnitStatus::Failed;
                state->error = import_error;
                state->diagnostics.push_back(import_error);
            }
            return false;
        }
        return lower_file(id, error);
    }

    std::vector<core::FileID> Unit::resolve_imports(core::FileID id,
                                                    std::string &error)
    {
        error.clear();
        FileState *state = get(id);
        if (state == nullptr)
        {
            error = "unknown source file";
            return {};
        }

        std::vector<std::string> names;
        std::string importer_path;
        {
            std::lock_guard<std::mutex> lock(state->mutex);
            names = state->import_names;
            importer_path = state->path;
        }

        std::vector<core::FileID> resolved;
        resolved.reserve(names.size());
        const std::string base = directory_of(importer_path);

        for (const std::string &module : names)
        {
            const std::string relative = module_to_path(module);

            std::optional<core::FileID> existing;
            std::vector<std::string> candidates;
            if (std::filesystem::path(relative).is_absolute())
            {
                candidates.push_back(relative);
            }
            else
            {
                candidates.push_back(join_path(base, relative));
                candidates.push_back(relative);
            }

            for (const std::string &candidate : candidates)
            {
                existing = sources_->get_file_id(candidate);
                if (existing.has_value())
                {
                    break;
                }
                const core::FileID loaded = sources_->add_file(candidate);
                if (loaded != core::INVALID_FILE_ID)
                {
                    existing = loaded;
                    break;
                }
            }

            if (!existing.has_value())
            {
                std::ostringstream message;
                message << "cannot resolve import \"" << module << "\" from "
                        << importer_path;
                if (!error.empty())
                {
                    error += '\n';
                }
                error += message.str();
                continue;
            }

            const core::FileID dependency = *existing;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                register_file(dependency, false);
            }
            pool_->add_dependency(id, dependency, support::DependencyKind::Import,
                                  pool_->intern_string(module));
            resolved.push_back(dependency);
        }

        {
            std::lock_guard<std::mutex> lock(state->mutex);
            state->imports = resolved;
        }
        return resolved;
    }

    void Unit::invalidate(core::FileID id)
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
                    const FileState *state = find_unlocked(candidate);
                    if (state == nullptr || seen.count(candidate) != 0)
                    {
                        continue;
                    }
                    const auto &imports = state->imports;
                    if (std::find(imports.begin(), imports.end(), current) !=
                        imports.end())
                    {
                        seen.insert(candidate);
                        queue.push_back(candidate);
                    }
                }
            }
        }

        for (const core::FileID file_id : affected)
        {
            FileState *state = get(file_id);
            if (state == nullptr)
            {
                continue;
            }
            std::lock_guard<std::mutex> lock(state->mutex);
            state->dirty = true;
            state->cir.clear();
            if (file_id == id)
            {
                state->ast.clear();
                state->status = UnitStatus::Loaded;
            }
            else if (state->status == UnitStatus::Verified ||
                     state->status == UnitStatus::Lowered)
            {
                state->status = UnitStatus::Parsed;
            }
        }
    }

    std::vector<core::FileID>
    Unit::topological_order(const std::vector<core::FileID> &roots) const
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
            const FileState *state = find_unlocked(id);
            if (state == nullptr)
            {
                return;
            }
            active.insert(id);
            for (const core::FileID dependency : state->imports)
            {
                visit(dependency);
            }
            active.erase(id);
            visited.insert(id);
            result.push_back(id);
        };

        const std::vector<core::FileID> starts =
            roots.empty() ? order_ : roots;
        for (const core::FileID id : starts)
        {
            visit(id);
        }
        return result;
    }

    bool Unit::has_cycle(std::vector<core::FileID> *cycle) const
    {
        std::lock_guard<std::mutex> lock(mutex_);
        std::unordered_map<core::FileID, std::uint8_t> color;
        std::vector<core::FileID> stack;

        std::function<bool(core::FileID)> visit = [&](core::FileID id) -> bool
        {
            color[id] = 1;
            stack.push_back(id);
            const FileState *state = find_unlocked(id);
            if (state != nullptr)
            {
                for (const core::FileID dependency : state->imports)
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

    bool Unit::all_ok() const
    {
        std::lock_guard<std::mutex> lock(mutex_);
        bool has_root = false;
        for (const core::FileID id : order_)
        {
            const FileState *state = find_unlocked(id);
            if (state == nullptr)
            {
                continue;
            }
            if (state->status == UnitStatus::Failed)
            {
                return false;
            }
            if (state->is_root)
            {
                has_root = true;
                if (state->status != UnitStatus::Verified)
                {
                    return false;
                }
            }
        }
        return has_root || order_.empty();
    }

    void Unit::clear()
    {
        std::lock_guard<std::mutex> lock(mutex_);
        files_.clear();
        order_.clear();
        if (sources_ != nullptr)
        {
            sources_->clear();
        }
        if (pool_ != nullptr)
        {
            pool_->clear();
        }
    }

} // namespace cora::driver
