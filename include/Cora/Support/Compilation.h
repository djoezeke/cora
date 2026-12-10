/**
 * @file Compilation.h
 * @brief Defines the top-level front-end compilation: shared services, root
 *        modules and inputs, serial/parallel execution, and diagnostics output.
 *
 * One `Compilation` owns the `SourceManager`, `InternPool`, `DiagnosticEngine`,
 * and the single `CompUnit` that tracks per-file parse/lower state. Root
 * modules are registered first; `compile()` resolves the transitive import
 * closure and processes files in dependency order. Repeated calls are
 * incremental and only reprocess files dirtied by edits or explicit
 * invalidation.
 */
#ifndef CORA_SUPPORT_COMPILATION_H
#define CORA_SUPPORT_COMPILATION_H

#include <Cora/Core/DiagnosticConfig.h>
#include <Cora/Support/CompUnit.h>
#include <Cora/Support/InternPool.h>
#include <Cora/Support/Module.h>
#include <Cora/Support/SourceManager.h>

#include <cstddef>
#include <cstdint>
#include <iosfwd>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

/** @brief Top-level compilation orchestration and shared front-end services. */
namespace cora
{

    /**
     * @brief User-configurable front-end options.
     */
    struct CompilationOptions
    {
        std::vector<std::string> inputs;        ///< Optional CLI-style inputs.
        std::vector<std::string> search_paths;  ///< Extra import search dirs.
        std::string local_cache_dir;            ///< Per-project cache root.
        std::string global_cache_dir;           ///< Global/user cache root.
        std::string cora_lib_dir;               ///< Standard-library root.
        std::size_t jobs = 0;                   ///< Worker count; 0 = auto.
        bool parallel = true;                   ///< Enable worker-pool phases.
        bool incremental = true;                ///< Reuse clean files in `compile()`.
        bool verify = true;                     ///< Verify CIR after lowering.
        bool keep_ast = true;                   ///< Retain ASTs after lowering.
        bool warnings_as_errors = false;        ///< Promote warnings to errors.
        bool color = true;                      ///< ANSI color in terminal output.
        std::size_t error_limit = 20;           ///< 0 means unlimited errors.
    };

    /**
     * @brief A complete Cora front-end compilation.
     *
     * `Compilation` owns the shared services for one compiler invocation:
     *
     * - the `core::SourceManager` that assigns stable file IDs and supplies
     *   line tables and source text;
     * - the `support::InternPool` that canonicalizes strings, symbols, types,
     *   comptime values, and the file dependency graph;
     * - the `diag::DiagnosticEngine` that buffers and renders diagnostics from
     *   parallel workers;
     * - one `CompUnit` that tracks per-file parse/lower state and modules.
     *
     * A compilation may contain several root modules (one per input file).
     * `compile()` parses the transitive import closure, rejects import cycles,
     * lowers files in dependency order, and may run independent parse and lower
     * jobs on a `driver::JobScheduler` worker pool. Repeated calls are
     * incremental: verified files are skipped unless `CompilationOptions::incremental`
     * is false or `CompUnit::invalidate`/`Compilation::update_file` dirtied them.
     *
     * All public methods are thread-safe with respect to the shared state;
     * `compile()` is serialized internally so two top-level compilations do not
     * interleave phase mutations.
     */
    class Compilation
    {
    public:
        /// @brief Options alias kept for the nested API.
        using Options = CompilationOptions;

        /**
         * @brief Logical path anchored at a well-known directory.
         *
         * Paths are resolved lazily by `resolve_path`, which keeps option
         * parsing independent of the host filesystem.
         */
        struct Path
        {
            /// @brief Directory that anchors `sub_path`.
            enum class Root : std::uint8_t
            {
                global_cache, ///< Per-user or system-wide cache.
                local_cache,  ///< Per-project cache.
                cora_lib,     ///< Cora standard library.
                cwd,          ///< Process working directory.
                fs_root,      ///< Filesystem root.
            };

            Root root = Root::cwd; ///< Anchor selection.
            std::string sub_path;  ///< Relative path appended to the anchor.
        };

        /// @brief Creates a compilation with the supplied options.
        explicit Compilation(Options options = {});

        Compilation(const Compilation &) = delete; ///< Owns shared services; not copyable.
        Compilation &operator=(const Compilation &) = delete; ///< Owns shared services; not copyable.

        /// @brief Returns the shared source manager.
        [[nodiscard]] const std::shared_ptr<core::SourceManager> &
        source_manager() const noexcept
        {
            return sources_;
        }

        /// @brief Returns the shared intern pool.
        [[nodiscard]] const std::shared_ptr<support::InternPool> &pool() const noexcept
        {
            return pool_;
        }

        /// @brief Returns the shared diagnostic engine.
        [[nodiscard]] const std::shared_ptr<diag::DiagnosticEngine> &
        diagnostics() const noexcept
        {
            return diagnostics_;
        }

        /// @brief Returns the compiled unit.
        [[nodiscard]] CompUnit &unit() noexcept { return *unit_; }

        /// @brief Returns the compiled unit.
        [[nodiscard]] const CompUnit &unit() const noexcept { return *unit_; }

        /// @brief Returns the active options.
        [[nodiscard]] const Options &options() const noexcept { return options_; }

        // ---- modules ------------------------------------------------------
        /**
         * @brief Creates or returns a module and applies standard search
         *        paths.
         *
         * @param[in] name Package name.
         * @param[in] is_root Mark the module as a top-level input.
         * @return The module reference, stable for this compilation.
         */
        Module &add_module(std::string name, bool is_root = false);

        /// @brief Finds a module by name.
        [[nodiscard]] Module *find_module(std::string_view name) const;

        /// @brief Returns every module in creation order.
        [[nodiscard]] std::vector<Module *> modules() const;

        /**
         * @brief Links two modules through an explicit import spelling.
         *
         * Explicit links take precedence over filesystem search in
         * `CompUnit::resolve_imports`.
         *
         * @param[in] importer Module containing the `import` declaration.
         * @param[in] import_name Spelling used by `import`.
         * @param[in] imported Module to bind.
         * @return True when both modules are non-null and the link was stored.
         */
        bool link_modules(Module &importer, std::string import_name,
                          Module &imported);

        // ---- inputs -------------------------------------------------------
        /**
         * @brief Adds a root source file and creates a root module for it.
         *
         * @param[in] path Filesystem path to a `.cora` file.
         * @return The source ID, or `INVALID_FILE_ID` when the file cannot be
         *         loaded.
         */
        core::FileID add_input(std::string path);

        /**
         * @brief Adds an in-memory root source file and a root module.
         *
         * @param[in] path Logical path used for diagnostics and imports.
         * @param[in] content Source text.
         * @return The source ID, or `INVALID_FILE_ID`.
         */
        core::FileID add_virtual_input(std::string path, std::string content);

        /**
         * @brief Adds a root source file to an existing module.
         *
         * @param[in] module Owning module; it becomes the root file's module.
         * @param[in] path Filesystem path to a `.cora` file.
         * @param[in] is_root Mark the file as a top-level input.
         * @return The source ID, or `INVALID_FILE_ID` when the file cannot be
         *         loaded.
         */
        core::FileID add_input(Module &module, std::string path,
                               bool is_root = true);

        /**
         * @brief Adds an in-memory root file to an existing module.
         *
         * @param[in] module Owning module; it becomes the root file's module.
         * @param[in] path Logical path used for diagnostics and imports.
         * @param[in] content Source text.
         * @param[in] is_root Mark the file as a top-level input.
         * @return The source ID, or `INVALID_FILE_ID`.
         */
        core::FileID add_virtual_input(Module &module, std::string path,
                                       std::string content,
                                       bool is_root = true);

        /// @brief Returns root source files in registration order.
        [[nodiscard]] std::vector<core::FileID> roots() const;

        // ---- execution ----------------------------------------------------
        /**
         * @brief Parses, resolves, lowers, and verifies all roots.
         *
         * The method consumes any files dirtied by previous edits and skips
         * clean verified files. Parse failures, unresolved imports, import
         * cycles, lowering failures, and verification failures are reported as
         * rich diagnostics through `diagnostics()`.
         *
         * @param[out] error First fatal error summary, or empty on success.
         * @return True when every root verified and no diagnostic error was
         *         reported.
         */
        bool compile(std::string &error);

        /**
         * @brief Compiles one root and its transitive imports.
         *
         * @param[in] id Root source file.
         * @param[out] error First fatal error summary, or empty on success.
         * @return True when the root verified.
         */
        bool compile_file(core::FileID id, std::string &error);

        /**
         * @brief Replaces a root/dependency source and invalidates dependents.
         *
         * @param[in] id Source file to update.
         * @param[in] content New source text.
         * @return True when the file exists.
         */
        bool update_file(core::FileID id, std::string content);

        /// @brief Returns true when every root is in a successful final phase.
        [[nodiscard]] bool all_ok() const;

        /**
         * @brief Attaches a built-in diagnostic output.
         *
         * @param[in,out] out Stream that receives rendered diagnostics.
         * @param[in] format Rendering format.
         */
        void add_console_output(std::ostream &out,
                                diag::DiagnosticFormat format =
                                    diag::DiagnosticFormat::Terminal);

        // ---- paths --------------------------------------------------------
        /**
         * @brief Resolves a logical path against its configured root.
         *
         * Cached environment lookups are intentionally avoided so repeated
         * calls are deterministic. Paths are returned with generic separators.
         *
         * @param[in] path Logical path.
         * @return Absolute path when a root is available, otherwise the
         *         relative `sub_path`.
         */
        [[nodiscard]] std::string resolve_path(const Path &path) const;

        /**
         * @brief Resolves one of the well-known path roots.
         *
         * @param[in] root Root to resolve.
         * @return Absolute root directory (may not exist yet).
         */
        [[nodiscard]] std::string root_directory(Path::Root root) const;

        // ---- housekeeping -------------------------------------------------
        /**
         * @brief Drops all file, module, source, and interned state.
         *
         * The diagnostic engine, its counters, and attached emitters are
         * retained so callers can reuse the compilation object.
         */
        void clear();

    private:
        /**
         * @brief Compiles roots in dependency order on the calling thread.
         *
         * @param[out] error First fatal error summary, or empty on success.
         * @return True when every root verified.
         */
        bool compile_serial(std::string &error);
        /**
         * @brief Compiles independent files using the job scheduler.
         *
         * @param[out] error First fatal error summary, or empty on success.
         * @return True when every root verified.
         */
        bool compile_parallel(std::string &error);
        /**
         * @brief Applies search paths and cache roots to a module.
         *
         * @param[in,out] module Module to configure.
         * @param[in] input_path Root input path used to derive local paths.
         */
        void configure_module(Module &module, std::string_view input_path);
        /**
         * @brief Derives a package name from an input path.
         *
         * @param[in] path Input path.
         * @return Stem of the file name.
         */
        [[nodiscard]] std::string module_name_for(std::string_view path) const;
        /**
         * @brief Returns the first recorded per-file error.
         *
         * @return Error summary, or an empty string when no file failed.
         */
        [[nodiscard]] std::string first_file_error() const;

        Options options_; ///< Active front-end options.
        std::shared_ptr<core::SourceManager> sources_; ///< Shared source store.
        std::shared_ptr<support::InternPool> pool_; ///< Shared intern/dependency store.
        std::shared_ptr<diag::DiagnosticEngine> diagnostics_; ///< Shared diagnostic sink.
        std::unique_ptr<CompUnit> unit_; ///< Per-file compilation state.
        std::vector<core::FileID> roots_; ///< Root source files in registration order.
        mutable std::mutex compile_mutex_; ///< Serializes top-level compile calls.
    };

} // namespace cora

#endif // CORA_SUPPORT_COMPILATION_H
