/**
 * @file Compilation.cpp
 * @brief Implements the top-level front-end compilation: shared services,
 *        root modules, path roots, incremental runs, and parallel phase
 *        scheduling.
 *
 * Serial and parallel paths intentionally share `CompUnit` semantics. The
 * parallel path only decides *when* parse/lower work runs; import closure,
 * invalidation, and diagnostics remain owned by the unit.
 */

#include <Cora/Core/DiagnosticEngine.h>
#include <Cora/Driver/JobScheduler.h>
#include <Cora/Support/Compilation.h>
#include <Cora/Support/CompUnit.h>
#include <Cora/Support/Module.h>

#include <algorithm>
#include <filesystem>
#include <functional>
#include <mutex>
#include <sstream>
#include <unordered_set>
#include <utility>

namespace cora
{
    namespace
    {
        /**
         * @brief Returns the directory portion of a path.
         *
         * @param[in] path Input path; may be empty.
         * @return Parent directory with generic separators.
         */
        [[nodiscard]] std::string parent_directory(std::string_view path)
        {
            return std::filesystem::path(path).parent_path().generic_string();
        }

        /**
         * @brief Returns true when `path` is absolute.
         *
         * @param[in] path Path to inspect.
         * @return True when the path is rooted.
         */
        [[nodiscard]] bool is_absolute(std::string_view path)
        {
            return std::filesystem::path(path).is_absolute();
        }

        /**
         * @brief Joins two paths using generic separators.
         *
         * @param[in] base Base directory.
         * @param[in] relative Relative path.
         * @return Joined path.
         */
        [[nodiscard]] std::string join_path(std::string_view base,
                                            std::string_view relative)
        {
            if (base.empty())
            {
                return std::string(relative);
            }
            std::filesystem::path result(base);
            result /= std::filesystem::path(relative);
            return result.lexically_normal().generic_string();
        }
    } // namespace

    Compilation::Compilation(Options options) : options_(std::move(options))
    {
        sources_ = std::make_shared<core::SourceManager>();
        pool_ = std::make_shared<support::InternPool>();

        diag::DiagnosticOptions diagnostic_options;
        diagnostic_options.error_limit = options_.error_limit;
        diagnostic_options.warnings_as_errors = options_.warnings_as_errors;
        diagnostic_options.color = options_.color;
        diagnostics_ =
            std::make_shared<diag::DiagnosticEngine>(diagnostic_options);

        CompUnit::Options unit_options;
        unit_options.verify = options_.verify;
        unit_options.keep_ast = options_.keep_ast;
        unit_ = std::make_unique<CompUnit>(sources_, pool_, diagnostics_,
                                           unit_options);

        for (const std::string &input : options_.inputs)
        {
            (void)add_input(input);
        }
    }

    // =======================================================================
    // Modules
    // =======================================================================
    Module &Compilation::add_module(std::string name, bool is_root)
    {
        Module &module = unit_->add_module(std::move(name), is_root);
        configure_module(module, {});
        return module;
    }

    Module *Compilation::find_module(std::string_view name) const
    {
        return unit_->find_module(name);
    }

    std::vector<Module *> Compilation::modules() const
    {
        return unit_->modules();
    }

    bool Compilation::link_modules(Module &importer, std::string import_name,
                                   Module &imported)
    {
        return importer.add_import(std::move(import_name), &imported);
    }

    void Compilation::configure_module(Module &module,
                                       std::string_view input_path)
    {
        if (!input_path.empty())
        {
            module.add_search_dir(parent_directory(input_path));
        }
        for (const std::string &search : options_.search_paths)
        {
            module.add_search_dir(search);
        }
        module.add_search_dir(root_directory(Path::Root::cora_lib));
        module.set_cache_dir(root_directory(Path::Root::local_cache));
    }

    std::string Compilation::module_name_for(std::string_view path) const
    {
        std::string name = std::filesystem::path(path).stem().string();
        if (name.empty())
        {
            name = "input";
        }
        return name;
    }

    // =======================================================================
    // Inputs
    // =======================================================================
    core::FileID Compilation::add_input(std::string path)
    {
        std::string name = module_name_for(path);
        std::string base = name;
        std::size_t suffix = 1;
        while (find_module(name) != nullptr)
        {
            name = base + "#" + std::to_string(++suffix);
        }

        Module &module = unit_->add_module(name, true);
        return add_input(module, std::move(path), true);
    }

    core::FileID Compilation::add_virtual_input(std::string path,
                                                std::string content)
    {
        std::string name = module_name_for(path);
        std::string base = name;
        std::size_t suffix = 1;
        while (find_module(name) != nullptr)
        {
            name = base + "#" + std::to_string(++suffix);
        }

        Module &module = unit_->add_module(name, true);
        return add_virtual_input(module, std::move(path), std::move(content),
                                 true);
    }

    core::FileID Compilation::add_input(Module &module, std::string path,
                                        bool is_root)
    {
        configure_module(module, path);
        const core::FileID id =
            unit_->add_file(std::move(path), is_root, &module);
        if (id == core::INVALID_FILE_ID)
        {
            return core::INVALID_FILE_ID;
        }
        if (is_root)
        {
            module.set_root(true);
            module.set_root_file(id);
            roots_.push_back(id);
        }
        else if (module.root_file() == core::INVALID_FILE_ID)
        {
            module.set_root_file(id);
        }
        return id;
    }

    core::FileID Compilation::add_virtual_input(Module &module,
                                                std::string path,
                                                std::string content,
                                                bool is_root)
    {
        configure_module(module, path);
        const core::FileID id = unit_->add_virtual_file(
            std::move(path), std::move(content), is_root, &module);
        if (id == core::INVALID_FILE_ID)
        {
            return core::INVALID_FILE_ID;
        }
        if (is_root)
        {
            module.set_root(true);
            module.set_root_file(id);
            roots_.push_back(id);
        }
        else if (module.root_file() == core::INVALID_FILE_ID)
        {
            module.set_root_file(id);
        }
        return id;
    }

    std::vector<core::FileID> Compilation::roots() const
    {
        return roots_;
    }

    // =======================================================================
    // Execution
    // =======================================================================
    bool Compilation::compile(std::string &error)
    {
        std::lock_guard<std::mutex> lock(compile_mutex_);
        error.clear();
        if (roots_.empty())
        {
            return unit_->all_ok();
        }

        if (!options_.incremental)
        {
            for (const core::FileID id : unit_->files())
            {
                unit_->invalidate(id);
            }
        }

        const bool parallel =
            options_.parallel && options_.jobs != 1 && roots_.size() > 0;
        const bool ok =
            parallel ? compile_parallel(error) : compile_serial(error);

        if (!ok)
        {
            if (error.empty())
            {
                error = first_file_error();
            }
            if (error.empty() && diagnostics_->has_errors())
            {
                error = "compilation failed";
            }
        }

        diagnostics_->flush();
        return ok && !diagnostics_->has_errors();
    }

    bool Compilation::compile_file(core::FileID id, std::string &error)
    {
        std::lock_guard<std::mutex> lock(compile_mutex_);
        const bool ok = unit_->compile_file(id, error);
        diagnostics_->flush();
        return ok && !diagnostics_->has_errors();
    }

    bool Compilation::compile_serial(std::string &error)
    {
        for (const core::FileID id : roots_)
        {
            std::string compile_error;
            if (!unit_->compile_file(id, compile_error))
            {
                if (error.empty())
                {
                    error = std::move(compile_error);
                }
            }
        }
        return error.empty() && unit_->all_ok();
    }

    bool Compilation::compile_parallel(std::string &error)
    {
        driver::JobScheduler scheduler(options_.jobs);

        std::mutex scheduled_mutex;
        std::unordered_set<core::FileID> scheduled;
        std::mutex failure_mutex;
        std::string first_error;

        auto record_failure = [&](std::string message)
        {
            std::lock_guard<std::mutex> lock(failure_mutex);
            if (first_error.empty())
            {
                first_error = std::move(message);
            }
        };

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
                [&, id]
                {
                    std::string parse_error;
                    if (!unit_->parse_file(id, parse_error))
                    {
                        record_failure(std::move(parse_error));
                        return;
                    }

                    std::string import_error;
                    const std::vector<core::FileID> imports =
                        unit_->resolve_imports(id, import_error);
                    if (!import_error.empty())
                    {
                        record_failure(import_error);
                        if (CompUnit::File *state = unit_->get(id);
                            state != nullptr)
                        {
                            std::lock_guard<std::mutex> lock(state->mutex);
                            state->status = CompUnitStatus::Failed;
                            state->dirty = false;
                            state->error = import_error;
                        }
                        return;
                    }

                    for (const core::FileID dependency : imports)
                    {
                        schedule_parse(dependency);
                    }
                });
        };

        for (const core::FileID id : roots_)
        {
            schedule_parse(id);
        }
        scheduler.wait();

        if (!first_error.empty())
        {
            error = first_error;
            return false;
        }

        std::vector<core::FileID> cycle;
        if (unit_->has_cycle(&cycle))
        {
            std::ostringstream message;
            message << "import cycle detected:";
            for (std::size_t index = 0; index < cycle.size(); ++index)
            {
                const CompUnit::File *state = unit_->get(cycle[index]);
                message << (index == 0 ? " " : " -> ")
                        << (state == nullptr ? std::string("<unknown>")
                                             : state->path);
            }
            error = message.str();

            if (!roots_.empty())
            {
                diag::Diagnostic diagnostic(diag::Severity::Error, error);
                unit_->report(roots_.front(), std::move(diagnostic));
            }
            return false;
        }

        const std::vector<core::FileID> order =
            unit_->topological_order(roots_);
        std::unordered_map<core::FileID, driver::JobHandle> lower_jobs;
        for (const core::FileID id : order)
        {
            std::vector<driver::JobHandle> dependencies;
            if (const CompUnit::File *state = unit_->get(id);
                state != nullptr)
            {
                std::vector<core::FileID> imports;
                {
                    std::lock_guard<std::mutex> lock(state->mutex);
                    imports = state->imports;
                }
                for (const core::FileID dependency : imports)
                {
                    const auto found = lower_jobs.find(dependency);
                    if (found != lower_jobs.end())
                    {
                        dependencies.push_back(found->second);
                    }
                }
            }

            const driver::JobHandle handle = scheduler.submit(
                "lower:" + std::to_string(id),
                [&, id]
                {
                    std::string lower_error;
                    if (!unit_->lower_file(id, lower_error))
                    {
                        record_failure(std::move(lower_error));
                    }
                },
                std::move(dependencies));
            lower_jobs.emplace(id, handle);
        }
        scheduler.wait();

        if (!first_error.empty())
        {
            error = first_error;
            return false;
        }
        if (!unit_->all_ok())
        {
            error = first_file_error();
            return false;
        }
        return true;
    }

    bool Compilation::update_file(core::FileID id, std::string content)
    {
        return unit_->update_file(id, std::move(content));
    }

    bool Compilation::all_ok() const
    {
        return unit_->all_ok();
    }

    void Compilation::add_console_output(std::ostream &out,
                                         diag::DiagnosticFormat format)
    {
        diagnostics_->add_output(format, *sources_, out);
    }

    std::string Compilation::first_file_error() const
    {
        for (const core::FileID id : unit_->files())
        {
            const CompUnit::File *state = unit_->get(id);
            if (state == nullptr)
            {
                continue;
            }
            std::lock_guard<std::mutex> lock(state->mutex);
            if (state->status == CompUnitStatus::Failed &&
                !state->error.empty())
            {
                return state->error;
            }
        }
        return {};
    }

    // =======================================================================
    // Paths
    // =======================================================================
    std::string Compilation::root_directory(Path::Root root) const
    {
        switch (root)
        {
        case Path::Root::global_cache:
            if (!options_.global_cache_dir.empty())
            {
                return options_.global_cache_dir;
            }
            try
            {
                return (std::filesystem::temp_directory_path() /
                        "cora-cache")
                    .generic_string();
            }
            catch (const std::filesystem::filesystem_error &)
            {
                return "cora-cache";
            }
        case Path::Root::local_cache:
            return options_.local_cache_dir.empty() ? ".cora-cache"
                                                    : options_.local_cache_dir;
        case Path::Root::cora_lib:
            return options_.cora_lib_dir.empty() ? "lib" : options_.cora_lib_dir;
        case Path::Root::cwd:
            try
            {
                return std::filesystem::current_path().generic_string();
            }
            catch (const std::filesystem::filesystem_error &)
            {
                return ".";
            }
        case Path::Root::fs_root:
            return std::filesystem::path("/").generic_string();
        }
        return {};
    }

    std::string Compilation::resolve_path(const Path &path) const
    {
        if (is_absolute(path.sub_path))
        {
            return std::filesystem::path(path.sub_path)
                .lexically_normal()
                .generic_string();
        }
        const std::string root = root_directory(path.root);
        if (root.empty())
        {
            return path.sub_path;
        }
        return join_path(root, path.sub_path);
    }

    // =======================================================================
    // Housekeeping
    // =======================================================================
    void Compilation::clear()
    {
        std::lock_guard<std::mutex> lock(compile_mutex_);
        roots_.clear();
        unit_->clear();
        sources_->clear();
        pool_->clear();
    }

} // namespace cora
