/**
 * @file Compilation.cpp
 * @brief Implements the parallel compilation session: unit table, dynamic
 *        front-end jobs, deterministic ordering, and Sema orchestration.
 */

#include <Cora/Driver/Compilation.h>
#include <Cora/AstGen/AstGen.h>
#include <Cora/Parser/Parser.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace cora::driver {
namespace {

constexpr std::size_t c_no_unit = static_cast<std::size_t>(-1);

/// @brief Returns the basename of `path` without its extension.
[[nodiscard]] std::string deriveModuleName(std::string_view path) {
    const std::size_t slash = path.find_last_of("/\\");
    const std::size_t start = slash == std::string_view::npos ? 0 : slash + 1;
    const std::size_t dot = path.find_last_of('.');
    return std::string(path.substr(
        start,
        dot != std::string_view::npos && dot > start ? dot - start
                                                     : std::string_view::npos));
}

/// @brief Returns the part of `path` after its last `::`.
[[nodiscard]] std::string_view lastComponent(std::string_view path) {
    const std::size_t split = path.rfind("::");
    return split == std::string_view::npos ? path : path.substr(split + 2);
}

/// @brief Returns a stable normalization used for unit deduplication.
[[nodiscard]] std::string canonicalizePath(std::string_view raw) {
    std::error_code error;
    std::filesystem::path path{std::string(raw)};
    std::filesystem::path result = std::filesystem::weakly_canonical(path, error);
    if (error) {
        error.clear();
        result = std::filesystem::absolute(path, error);
        if (error) {
            result = path;
        }
    }
    return result.lexically_normal().generic_string();
}

/// @brief Strips an import selection and a leading current-module marker.
[[nodiscard]] std::string normalizeImportName(std::string_view raw) {
    std::string path(raw);
    const std::size_t selection = path.find("::{");
    if (selection != std::string::npos) {
        path.erase(selection);
    }
    if (path.starts_with("::")) {
        path.erase(0, 2);
    }
    return path;
}

/// @brief Converts an import path like `std::io` into `std/io.cora`.
[[nodiscard]] std::string importRelativePath(std::string_view raw) {
    const std::string normalized = normalizeImportName(raw);
    std::string path;
    path.reserve(normalized.size() + 5);
    for (std::size_t index = 0; index < normalized.size(); ++index) {
        const char ch = normalized[index];
        if (ch == ':' && index + 1 < normalized.size() &&
            normalized[index + 1] == ':') {
            path.push_back('/');
            ++index;
        } else if (ch == '\\') {
            path.push_back('/');
        } else {
            path.push_back(ch);
        }
    }
    if (!path.empty() && !path.ends_with(".cora")) {
        path += ".cora";
    }
    return path;
}

/// @brief Joins a directory and a relative path using portable separators.
[[nodiscard]] std::string joinPath(std::string_view directory,
                                   std::string_view relative) {
    if (directory.empty()) {
        return std::string(relative);
    }
    return (std::filesystem::path(std::string(directory)) /
            std::filesystem::path(std::string(relative)))
        .lexically_normal()
        .generic_string();
}

/// @brief Reads an entire file into memory.
[[nodiscard]] bool readFile(const std::string& path, std::string& source) {
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        return false;
    }
    source.assign(std::istreambuf_iterator<char>(input),
                  std::istreambuf_iterator<char>());
    return !input.bad();
}

/// @brief Chooses the active worker count for the options.
[[nodiscard]] std::size_t selectWorkerCount(
    const CompilationOptions& options) noexcept {
    if (!options.parallel) {
        return 1;
    }
    if (options.jobs == 0) {
        return core::WorkerPool::default_worker_count();
    }
    return options.jobs;
}

}  // namespace

struct Compilation::Impl final {
    explicit Impl(CompilationOptions opts)
        : options(std::move(opts)), worker_count(selectWorkerCount(this->options)) {}

    /// @brief Ensures the worker pool exists when parallel work is enabled.
    core::WorkerPool* workerPool() {
        if (worker_count <= 1) {
            return nullptr;
        }
        if (!pool) {
            pool = std::make_unique<core::WorkerPool>(worker_count);
        }
        return pool.get();
    }

    /// @brief Registers `unit` in the path and module lookup tables.
    ///
    /// `explicit_module` marks a module supplied by the embedder under an
    /// explicit name. `lookup_by_name` controls whether the name also acts as
    /// a fallback for root/preloaded files. Automatically discovered import
    /// files are deliberately absent from the name maps: two files in
    /// different directories may share a basename, and resolving them by
    /// name would depend on which parallel worker loaded first.
    std::size_t addUnitLocked(std::unique_ptr<Unit> unit, bool explicit_module,
                              bool lookup_by_name = true) {
        const std::size_t id = units.size();
        unit->id = id;
        const std::string canonical = unit->canonical_path;
        const std::string module = unit->module_name;
        units.push_back(std::move(unit));
        by_canonical.emplace(canonical, id);
        if (!module.empty() && lookup_by_name) {
            if (explicit_module) {
                explicit_modules.try_emplace(module, id);
            }
            fallback_modules.try_emplace(module, id);
        }
        return id;
    }

    /// @brief Finds a preloaded or explicit unit by module name.
    [[nodiscard]] std::size_t findModuleLocked(const std::string& path) const {
        if (const auto found = explicit_modules.find(path);
            found != explicit_modules.end()) {
            return found->second;
        }
        if (const auto found = fallback_modules.find(path);
            found != fallback_modules.end()) {
            return found->second;
        }
        const std::string_view last = lastComponent(path);
        if (last != path) {
            if (const auto found = explicit_modules.find(std::string(last));
                found != explicit_modules.end()) {
                return found->second;
            }
            if (const auto found = fallback_modules.find(std::string(last));
                found != fallback_modules.end()) {
                return found->second;
            }
        }
        return c_no_unit;
    }

    /// @brief Marks a reachable unit scheduled, adding it to `newlyScheduled`.
    std::uint32_t touchUnitLocked(std::size_t id,
                                  std::vector<std::size_t>& newlyScheduled) {
        Unit* unit = units[id].get();
        if (!unit->scheduled) {
            unit->scheduled = true;
            unit->state = UnitState::Queued;
            newlyScheduled.push_back(id);
        }
        return static_cast<std::uint32_t>(id);
    }

    /// @brief Resolves one import and schedules its target when necessary.
    std::uint32_t resolveImport(std::string_view raw_name,
                                const std::string& importer_path,
                                std::vector<std::size_t>& newlyScheduled) {
        const std::string normalized = normalizeImportName(raw_name);
        const std::string relative = importRelativePath(raw_name);
        if (normalized.empty() || relative.empty()) {
            return INVALID_IMPORT_TARGET;
        }

        std::lock_guard<std::mutex> lock(mutex);

        if (const std::size_t found = findModuleLocked(normalized);
            found != c_no_unit) {
            return touchUnitLocked(found, newlyScheduled);
        }

        std::vector<std::string> candidates;
        if (std::filesystem::path(relative).is_absolute()) {
            candidates.push_back(relative);
        } else {
            const std::filesystem::path importer(importer_path);
            std::string directory = importer.parent_path().generic_string();
            candidates.push_back(joinPath(directory, relative));
            for (const std::string& search : options.search_paths) {
                const std::string candidate = joinPath(search, relative);
                if (std::find(candidates.begin(), candidates.end(), candidate) ==
                    candidates.end()) {
                    candidates.push_back(candidate);
                }
            }
        }

        for (const std::string& candidate : candidates) {
            const std::string canonical = canonicalizePath(candidate);
            if (const auto found = by_canonical.find(canonical);
                found != by_canonical.end()) {
                return touchUnitLocked(found->second, newlyScheduled);
            }
            std::error_code error;
            if (!std::filesystem::is_regular_file(candidate, error) || error) {
                continue;
            }
            auto unit = std::make_unique<Unit>();
            unit->is_root = false;
            unit->has_source = false;
            unit->scheduled = true;
            unit->state = UnitState::Queued;
            // Use the canonical path for automatically discovered files so
            // the display path and diagnostics do not depend on which
            // importer happened to resolve the file first.
            unit->path = canonical;
            unit->canonical_path = canonical;
            unit->module_name = deriveModuleName(canonical);
            const std::size_t id =
                addUnitLocked(std::move(unit), false, false);
            newlyScheduled.push_back(id);
            return static_cast<std::uint32_t>(id);
        }
        return INVALID_IMPORT_TARGET;
    }

    /// @brief Loads, parses, lowers, and resolves imports for one unit.
    bool lowerUnit(Unit& unit, std::vector<std::size_t>& newlyScheduled) {
        if (!unit.has_source) {
            std::string source;
            const std::string read_path =
                unit.canonical_path.empty() ? unit.path : unit.canonical_path;
            if (!readFile(read_path, source)) {
                unit.errors.push_back("cannot read source file");
                return false;
            }
            unit.source = std::move(source);
            unit.has_source = true;
        }

        parser::Parser parser(unit.source);
        (void)parser.parse();
        unit.ast = std::move(parser.ast());
        if (unit.ast.hasErrors()) {
            std::ostringstream message;
            message << unit.ast.errors.size() << " parse error(s)\n";
            for (const ast::ParseError& error : unit.ast.errors) {
                message << "byte " << error.span.start_offset << ": "
                        << error.message << '\n';
            }
            unit.errors.push_back(message.str());
            return false;
        }

        AstGen generator(unit.ast, unit.cir);
        generator.generate();
        unit.import_targets.assign(unit.cir.imports.size(),
                                   INVALID_IMPORT_TARGET);
        for (std::size_t index = 0; index < unit.cir.imports.size(); ++index) {
            unit.import_targets[index] =
                resolveImport(unit.cir.imports[index].name, unit.path,
                              newlyScheduled);
        }
        return true;
    }

    /// @brief Runs one front-end job and records its terminal unit state.
    void processUnit(std::size_t id, std::vector<std::size_t>& newlyScheduled) {
        Unit* unit = nullptr;
        {
            std::lock_guard<std::mutex> lock(mutex);
            unit = units[id].get();
            unit->state = UnitState::Running;
        }
        bool ok = false;
        try {
            ok = lowerUnit(*unit, newlyScheduled);
        } catch (...) {
            unit->errors.push_back("internal front-end error");
            ok = false;
        }
        {
            std::lock_guard<std::mutex> lock(mutex);
            unit->state = ok ? UnitState::Done : UnitState::Failed;
        }
    }

    /// @brief Processes one unit on a worker, submitting discovered imports.
    void runParallelJob(std::size_t id) {
        std::vector<std::size_t> newlyScheduled;
        processUnit(id, newlyScheduled);
        for (const std::size_t next : newlyScheduled) {
            core::WorkerPool* workers = workerPool();
            if (workers != nullptr) {
                workers->submit([this, next] { runParallelJob(next); });
            }
        }
    }

    CompilationOptions options;
    std::size_t worker_count = 1;
    std::unique_ptr<core::WorkerPool> pool;
    support::InternPool intern;
    mutable std::mutex mutex;
    std::vector<std::unique_ptr<Unit>> units;
    std::vector<std::size_t> roots;
    std::unordered_map<std::string, std::size_t> by_canonical;
    std::unordered_map<std::string, std::size_t> explicit_modules;
    std::unordered_map<std::string, std::size_t> fallback_modules;
    bool compiled = false;
    bool front_ok = false;
    std::vector<FrontEndDiagnostic> front_diagnostics;
    sema::Result analysis_result;
    std::vector<Unit*> ordered;
};

Compilation::Compilation(CompilationOptions options)
    : impl_(std::make_unique<Impl>(std::move(options))) {}

Compilation::~Compilation() = default;

std::size_t Compilation::add_root_file(std::string path) {
    if (path.empty()) {
        return static_cast<std::size_t>(-1);
    }
    const std::string canonical = canonicalizePath(path);
    std::lock_guard<std::mutex> lock(impl_->mutex);
    if (const auto found = impl_->by_canonical.find(canonical);
        found != impl_->by_canonical.end()) {
        Unit* existing = impl_->units[found->second].get();
        if (!existing->is_root) {
            existing->is_root = true;
            existing->root_index = impl_->roots.size();
            impl_->roots.push_back(existing->id);
        }
        return existing->id;
    }
    auto unit = std::make_unique<Unit>();
    unit->is_root = true;
    unit->root_index = impl_->roots.size();
    unit->has_source = false;
    unit->scheduled = false;
    unit->state = UnitState::Preloaded;
    unit->path = std::move(path);
    unit->canonical_path = canonical;
    unit->module_name = deriveModuleName(unit->path);
    const std::size_t id = impl_->addUnitLocked(std::move(unit), false);
    impl_->roots.push_back(id);
    return id;
}

std::size_t Compilation::add_root_source(std::string path, std::string source,
                                         std::string module_name) {
    if (path.empty()) {
        return static_cast<std::size_t>(-1);
    }
    const bool explicit_name = !module_name.empty();
    if (!explicit_name) {
        module_name = deriveModuleName(path);
    }
    const std::string canonical = canonicalizePath(path);
    std::lock_guard<std::mutex> lock(impl_->mutex);
    if (const auto found = impl_->by_canonical.find(canonical);
        found != impl_->by_canonical.end()) {
        Unit* existing = impl_->units[found->second].get();
        if (!existing->is_root) {
            existing->is_root = true;
            existing->root_index = impl_->roots.size();
            impl_->roots.push_back(existing->id);
        }
        return existing->id;
    }
    auto unit = std::make_unique<Unit>();
    unit->is_root = true;
    unit->root_index = impl_->roots.size();
    unit->has_source = true;
    unit->scheduled = false;
    unit->state = UnitState::Preloaded;
    unit->path = std::move(path);
    unit->canonical_path = canonical;
    unit->module_name = std::move(module_name);
    unit->source = std::move(source);
    const std::size_t id = impl_->addUnitLocked(std::move(unit), explicit_name);
    impl_->roots.push_back(id);
    return id;
}

std::size_t Compilation::add_source_unit(std::string module_name,
                                         std::string path,
                                         std::string source) {
    if (module_name.empty() || path.empty()) {
        return static_cast<std::size_t>(-1);
    }
    const std::string canonical = canonicalizePath(path);
    std::lock_guard<std::mutex> lock(impl_->mutex);
    if (const auto found = impl_->by_canonical.find(canonical);
        found != impl_->by_canonical.end()) {
        return found->second;
    }
    auto unit = std::make_unique<Unit>();
    unit->is_root = false;
    unit->has_source = true;
    unit->scheduled = false;
    unit->state = UnitState::Preloaded;
    unit->path = std::move(path);
    unit->canonical_path = canonical;
    unit->module_name = std::move(module_name);
    unit->source = std::move(source);
    return impl_->addUnitLocked(std::move(unit), true);
}

bool Compilation::compile() {
    Impl& state = *impl_;
    if (state.compiled) {
        return state.front_ok;
    }

    core::WorkerPool* workers = state.workerPool();
    const bool parallel = workers != nullptr && workers->worker_count() > 1;
    std::string worker_error;
    bool worker_failed = false;

    std::vector<std::size_t> initial;
    {
        std::lock_guard<std::mutex> lock(state.mutex);
        for (const std::size_t id : state.roots) {
            Unit* unit = state.units[id].get();
            if (!unit->scheduled) {
                unit->scheduled = true;
                unit->state = UnitState::Queued;
                initial.push_back(id);
            }
        }
    }

    if (parallel) {
        bool submitting = true;
        try {
            for (const std::size_t id : initial) {
                workers->submit([&state, id] { state.runParallelJob(id); });
            }
            submitting = false;
            workers->wait_idle();
        } catch (const std::exception& error) {
            if (submitting) {
                // Drain jobs already queued; they reference `state`.
                try {
                    workers->wait_idle();
                } catch (...) {
                }
            }
            worker_failed = true;
            worker_error = error.what();
        } catch (...) {
            if (submitting) {
                try {
                    workers->wait_idle();
                } catch (...) {
                }
            }
            worker_failed = true;
            worker_error = "unknown front-end worker failure";
        }
    } else {
        std::deque<std::size_t> queue(initial.begin(), initial.end());
        while (!queue.empty()) {
            const std::size_t id = queue.front();
            queue.pop_front();
            std::vector<std::size_t> newlyScheduled;
            state.processUnit(id, newlyScheduled);
            for (const std::size_t next : newlyScheduled) {
                queue.push_back(next);
            }
        }
    }

    {
        std::lock_guard<std::mutex> lock(state.mutex);
        for (const auto& entry : state.units) {
            if (entry->state == UnitState::Running ||
                entry->state == UnitState::Queued) {
                entry->state = UnitState::Failed;
                entry->errors.push_back(
                    worker_failed ? worker_error
                                  : std::string("front-end job did not complete"));
            }
        }
        state.ordered.clear();
        for (const auto& entry : state.units) {
            if (entry->scheduled) {
                state.ordered.push_back(entry.get());
            }
        }
        std::stable_sort(
            state.ordered.begin(), state.ordered.end(),
            [](const Unit* a, const Unit* b) {
                if (a->is_root != b->is_root) {
                    return a->is_root;
                }
                if (a->is_root) {
                    return a->root_index < b->root_index;
                }
                if (a->canonical_path != b->canonical_path) {
                    return a->canonical_path < b->canonical_path;
                }
                return a->path < b->path;
            });
        state.front_diagnostics.clear();
        bool ok = !worker_failed;
        for (Unit* unit : state.ordered) {
            if (unit->state != UnitState::Done) {
                ok = false;
            }
            for (const std::string& error : unit->errors) {
                state.front_diagnostics.push_back(
                    FrontEndDiagnostic{unit->path, error});
            }
        }
        state.front_ok = ok;

        std::vector<std::uint32_t> remap(state.units.size(),
                                         INVALID_IMPORT_TARGET);
        for (std::size_t index = 0; index < state.ordered.size(); ++index) {
            remap[state.ordered[index]->id] = static_cast<std::uint32_t>(index);
        }
        for (Unit* unit : state.ordered) {
            for (std::uint32_t& target : unit->import_targets) {
                if (target != INVALID_IMPORT_TARGET &&
                    target < remap.size()) {
                    target = remap[target];
                } else {
                    target = INVALID_IMPORT_TARGET;
                }
            }
        }
    }

    if (!state.front_ok) {
        state.analysis_result = sema::Result{};
        state.compiled = true;
        return false;
    }

    std::vector<sema::SourceModule> modules;
    modules.reserve(state.ordered.size());
    for (Unit* unit : state.ordered) {
        sema::SourceModule module;
        module.name = unit->module_name;
        module.cir = &unit->cir;
        module.path = unit->path;
        module.import_targets = unit->import_targets;
        modules.push_back(std::move(module));
    }
    try {
        state.analysis_result = sema::analyze(
            modules, state.intern, sema::Options{},
            state.worker_count > 1 ? state.workerPool() : nullptr);
    } catch (const std::exception& error) {
        state.analysis_result = sema::Result{};
        sema::Diagnostic diagnostic;
        diagnostic.severity = sema::Severity::Error;
        diagnostic.id = diag::DiagID::err_invalid_operation;
        diagnostic.module = 0;
        diagnostic.offset = 0;
        diagnostic.line = 1;
        diagnostic.column = 1;
        diagnostic.message =
            std::string("internal semantic-analysis error: ") + error.what();
        state.analysis_result.diagnostics.push_back(std::move(diagnostic));
    } catch (...) {
        state.analysis_result = sema::Result{};
        sema::Diagnostic diagnostic;
        diagnostic.severity = sema::Severity::Error;
        diagnostic.id = diag::DiagID::err_invalid_operation;
        diagnostic.module = 0;
        diagnostic.offset = 0;
        diagnostic.line = 1;
        diagnostic.column = 1;
        diagnostic.message = "internal semantic-analysis error";
        state.analysis_result.diagnostics.push_back(std::move(diagnostic));
    }
    state.compiled = true;
    return true;
}

bool Compilation::frontEndSucceeded() const noexcept {
    return impl_->front_ok;
}

const std::vector<FrontEndDiagnostic>& Compilation::frontEndDiagnostics()
    const noexcept {
    return impl_->front_diagnostics;
}

const sema::Result& Compilation::analysis() const noexcept {
    return impl_->analysis_result;
}

support::InternPool& Compilation::pool() noexcept { return impl_->intern; }

const support::InternPool& Compilation::pool() const noexcept {
    return impl_->intern;
}

const std::vector<Unit*>& Compilation::orderedUnits() const noexcept {
    return impl_->ordered;
}

std::size_t Compilation::workerCount() const noexcept {
    return impl_->worker_count;
}

}  // namespace cora::driver
