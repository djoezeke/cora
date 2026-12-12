/**
 * @file CompUnit.h
 * @brief Defines the Zig-style compilation unit: the per-file state machine,
 *        module graph, import resolution, dependency ordering, and invalidation.
 *
 * `CompUnit` borrows the shared `SourceManager`, `InternPool`, and
 * `DiagnosticEngine` from `Compilation` and owns every `File` and `Module`.
 * Each file advances through load/parse/lower/verify and retains its AST and
 * CIR until invalidated. A file edit marks the file and all transitive
 * importers dirty so the next compile rebuilds exactly the affected closure.
 */
#ifndef CORA_SUPPORT_COMPUNIT_H
#define CORA_SUPPORT_COMPUNIT_H

#include <Cora/AST/AST.h>
#include <Cora/CIR/CIR.h>
#include <Cora/Core/Diagnostic.h>
#include <Cora/Support/InternPool.h>
#include <Cora/Support/Module.h>
#include <Cora/Support/SourceLocation.h>
#include <Cora/Support/SourceManager.h>

#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace cora::diag
{
    class DiagnosticEngine; ///< Shared diagnostic sink; see DiagnosticEngine.h.
}

/** @brief Compilation-unit orchestration and shared front-end services. */
namespace cora
{

    /**
     * @brief Lifecycle of one source file inside a `CompUnit`.
     *
     * A file advances `Unloaded -> Loaded -> Parsed -> Lowered -> Verified`.
     * `Failed` is terminal for the current revision and is cleared by
     * `CompUnit::invalidate` or by replacing the file contents.
     */
    enum class CompUnitStatus : std::uint8_t
    {
        Unloaded, ///< Registered but no source buffer has been loaded.
        Loaded,   ///< Source text is available in the `SourceManager`.
        Parsed,   ///< Lexing and parsing produced a valid AST.
        Lowered,  ///< CIR was produced but not verified.
        Verified, ///< CIR and the CFG passed verification.
        Failed,   ///< Parsing or lowering failed for this revision.
    };

    /**
     * @brief Returns a stable, human-readable name for `status`.
     *
     * @param[in] status Status to name.
     * @return Lowercase status name (`"verified"`, `"failed"`, ...).
     */
    [[nodiscard]] const char *comp_unit_status_name(CompUnitStatus status) noexcept;

    /**
     * @brief Front-end policy for a compilation unit.
     */
    struct CompUnitOptions
    {
        bool verify = true;       ///< Run `cir::Verifier` after lowering.
        bool keep_ast = true;     ///< Retain ASTs after lowering.
        bool keep_source = true;  ///< Cache source text inside `File`.
        bool record_diagnostics = true; ///< Record rich diagnostics per file.
        bool clear_ast_on_invalidate = false; ///< Drop AST when a file is dirtied.
    };

    /**
     * @brief A Zig-style compilation unit (`Zcu`) for the Cora front end.
     *
     * `CompUnit` owns the per-file parse/lower state and the module graph. It
     * borrows three shared services supplied by `Compilation`:
     *
     * - `core::SourceManager` for stable source identities, line tables, and
     *   content revisions;
     * - `support::InternPool` for canonical strings, symbols, types, comptime
     *   values, and the file dependency graph;
     * - `diag::DiagnosticEngine` for thread-safe, buffered diagnostics.
     *
     * Files are addressed by the `FileID` assigned by the source manager.
     * Every public method is safe to call from multiple worker threads:
     * the unit's file table and each `File` are protected by mutexes. The
     * returned raw `File` pointers remain valid until `clear()` or until the
     * `CompUnit` is destroyed; callers that read mutable fields concurrently
     * must hold `File::mutex`.
     *
     * Lowering itself is not parallel: two files may be parsed concurrently,
     * and independent files may be lowered concurrently, but a single `File`
     * has one phase mutation at a time.
     */
    class CompUnit
    {
    public:
        /**
         * @brief Per-file filesystem identity used by incremental builds.
         *
         * The values are advisory metadata: the compiler treats a changed
         * `hash` (or a changed source-manager revision) as invalidation, and
         * uses `size`/`modified_ns` only to avoid re-reading unchanged files.
         */
        struct Stat
        {
            std::uint64_t size = 0;        ///< Source size in bytes.
            std::uint64_t modified_ns = 0; ///< Last modification time, nanoseconds.
            std::uint64_t hash = 0;        ///< FNV-1a hash of the source bytes.
            bool valid = false;            ///< True once populated from a buffer.

            /// @brief Returns true when a hash or size has been recorded.
            [[nodiscard]] bool is_valid() const noexcept
            {
                return valid || size != 0 || hash != 0;
            }
        };

        /// @brief Logical path root for a source file.
        struct Path
        {
            /// @brief Root that anchors `sub_path`.
            enum class Root : std::uint8_t
            {
                cwd,          ///< Process working directory.
                fs_root,      ///< Filesystem root (drive root on Windows).
                local_cache,  ///< Per-project cache directory.
                global_cache, ///< Per-user/global cache directory.
                lib_dir,      ///< Cora standard-library directory.
            };

            Root root = Root::cwd; ///< Anchor for `sub_path`.
            std::string sub_path;  ///< Path relative to the selected root.
        };

        /**
         * @brief One source file and its front-end state.
         *
         * `tree` and `cir` are owned by the file. `prev_cir` keeps the last
         * successfully verified CIR across an invalidation so incremental
         * diagnostics or cache writers can compare revisions; it is replaced
         * on the next successful lower.
         */
        struct File
        {
            using Status = CompUnitStatus; ///< Compatibility alias.

            core::FileID id = core::INVALID_FILE_ID; ///< Stable source identity.
            std::string path;                        ///< Normalized filesystem path.
            std::string module_path;                 ///< Logical import path, if any.
            Status status = Status::Unloaded;        ///< Current phase.
            bool is_root = false;                    ///< True for input files.
            bool is_builtin = false;                 ///< True for embedded sources.
            bool dirty = false;                      ///< Needs reparse/re-lower.
            bool module_changed = false;             ///< Imports may need rebuilding.
            std::uint64_t revision = 0;              ///< Bumped after successful parse and lower.
            Stat stat;                               ///< Filesystem identity metadata.
            Path path_info;                          ///< Logical root-relative path.
            std::string source;                      ///< Cached source text, if retained.

            ast::AST tree;                           ///< Parsed AST for this revision.
            cir::CIR cir;                            ///< Lowered CIR for this revision.
            cir::CIR prev_cir;                       ///< Last verified CIR, if any.

            std::vector<core::FileID> imports;       ///< Resolved import edge targets.
            std::vector<std::string> import_names;   ///< Import spellings in source order.

            /// @brief Import spelling plus the source span used for diagnostics.
            struct ImportRequest
            {
                std::string module;        ///< Requested module spelling.
                std::vector<std::string> symbols; ///< Selected symbols; empty selects all.
                core::SourceSpan span{};   ///< Span of the import string token.
            };
            std::vector<ImportRequest> import_requests; ///< Rich import records.

            std::vector<support::SymbolId> dependencies; ///< Symbols used by CIR and selected imports.
            std::vector<diag::Diagnostic> diagnostics;   ///< Rich diagnostics for this file.
            std::string error;                         ///< First fatal error message.

            Module *module = nullptr; ///< Owning package, or `nullptr`.
            mutable std::mutex mutex; ///< Guards all mutable fields above.

            /// @brief Returns true when a valid AST exists for this revision.
            [[nodiscard]] bool has_tree() const noexcept
            {
                return status == Status::Parsed || status == Status::Lowered ||
                       status == Status::Verified;
            }

            /// @brief Returns true when CIR exists for this revision.
            [[nodiscard]] bool has_cir() const noexcept
            {
                return status == Status::Lowered || status == Status::Verified;
            }

            /// @brief Returns true when the current revision failed.
            [[nodiscard]] bool failed() const noexcept
            {
                return status == Status::Failed;
            }

            /// @brief Returns true when CIR was produced and verified.
            [[nodiscard]] bool verified() const noexcept
            {
                return status == Status::Verified;
            }
        };

        /// @brief Front-end policy alias kept for the nested API.
        using Options = CompUnitOptions;

        /**
         * @brief Creates a compilation unit.
         *
         * When a service pointer is null, a fresh instance is allocated and
         * owned by the unit. `Compilation` always supplies its shared
         * instances so all units observe the same source IDs and interned
         * values.
         *
         * @param[in] sources Source manager to borrow.
         * @param[in] pool Canonical intern pool to borrow.
         * @param[in] diagnostics Diagnostic engine to borrow.
         * @param[in] options Front-end policy.
         */
        explicit CompUnit(
            std::shared_ptr<core::SourceManager> sources = nullptr,
            std::shared_ptr<support::InternPool> pool = nullptr,
            std::shared_ptr<diag::DiagnosticEngine> diagnostics = nullptr,
            Options options = {});

        CompUnit(const CompUnit &) = delete; ///< Owns files/modules; not copyable.
        CompUnit &operator=(const CompUnit &) = delete; ///< Owns files/modules; not copyable.

        /// @brief Returns the shared source manager.
        [[nodiscard]] const std::shared_ptr<core::SourceManager> &
        source_manager() const noexcept
        {
            return sources_;
        }

        /**
         * @brief Returns the most recent source loading/validation failure.
         *
         * The value is copied under the unit mutex. Failed `add_file`,
         * `add_virtual_file`, `update_file`, and `reload_file` calls store
         * their precise encoding error here and also report an error
         * diagnostic through the shared diagnostic engine.
         */
        [[nodiscard]] core::SourceLoadError last_load_error() const;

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

        /// @brief Returns the active front-end policy.
        [[nodiscard]] const Options &options() const noexcept { return options_; }

        // ---- modules ------------------------------------------------------
        /**
         * @brief Creates a module or returns the existing module with `name`.
         *
         * The returned reference remains valid for the lifetime of the unit.
         *
         * @param[in] name Package name.
         * @param[in] is_root Mark the module as a top-level input.
         * @return The module reference.
         */
        Module &add_module(std::string name, bool is_root = false);

        /**
         * @brief Finds a module by name.
         *
         * @param[in] name Package name.
         * @return The module, or `nullptr`.
         */
        [[nodiscard]] Module *find_module(std::string_view name) const;

        /**
         * @brief Returns the module that owns `file`.
         *
         * @param[in] file Source file ID.
         * @return Owning module, or `nullptr` when the file is unknown.
         */
        [[nodiscard]] Module *module_for(core::FileID file) const;

        /// @brief Returns every module in creation order.
        [[nodiscard]] std::vector<Module *> modules() const;

        // ---- file registration -------------------------------------------
        /**
         * @brief Registers an in-memory source file.
         *
         * @param[in] path Normalized or normalize-able virtual path.
         * @param[in] content Source text.
         * @param[in] is_root Mark the file as a top-level input.
         * @param[in] module Owning module; when null the root/default module
         *        is used.
         * @return The source ID, or `INVALID_FILE_ID` on failure.
         */
        core::FileID add_virtual_file(std::string path, std::string content,
                                      bool is_root = false,
                                      Module *module = nullptr);

        /**
         * @brief Loads a file from disk and registers it.
         *
         * @param[in] path Filesystem path.
         * @param[in] is_root Mark the file as a top-level input.
         * @param[in] module Owning module; when null the root/default module
         *        is used.
         * @return The source ID, or `INVALID_FILE_ID` when the file cannot be
         *         read.
         */
        core::FileID add_file(std::string path, bool is_root = false,
                              Module *module = nullptr);

        /**
         * @brief Replaces a file's contents and invalidates its dependents.
         *
         * The source manager revision is advanced, the file loses its AST
         * and CIR, and every transitive importer is marked dirty so the next
         * `compile_file`/`compile_all` re-lowers it.
         *
         * @param[in] id Source file ID.
         * @param[in] content New source text.
         * @return True when the file exists and was updated.
         */
        bool update_file(core::FileID id, std::string content);

        /**
         * @brief Re-reads a file from disk and invalidates its dependents.
         *
         * @param[in] id Source file ID.
         * @return True when the file exists and was re-read.
         */
        bool reload_file(core::FileID id);

        /// @brief Returns the file state for `id`, or `nullptr`.
        [[nodiscard]] File *get(core::FileID id);

        /// @brief Returns the file state for `id`, or `nullptr`.
        [[nodiscard]] const File *get(core::FileID id) const;

        /// @brief Returns the file state for a normalized path, or `nullptr`.
        [[nodiscard]] File *get(std::string_view path);

        /// @brief Returns the file state for a normalized path, or `nullptr`.
        [[nodiscard]] const File *get(std::string_view path) const;

        /// @brief Returns every registered file in registration order.
        [[nodiscard]] std::vector<core::FileID> files() const;

        /// @brief Returns every root input file in registration order.
        [[nodiscard]] std::vector<core::FileID> roots() const;

        /// @brief Returns the number of registered files.
        [[nodiscard]] std::size_t size() const;

        // ---- phases -------------------------------------------------------
        /**
         * @brief Lexes and parses one file.
         *
         * Parsing is idempotent until the file or one of its contents is
         * invalidated. Parse errors are converted into rich diagnostics and
         * leave the file in `Failed`.
         *
         * @param[in] id Source file ID.
         * @param[out] error First fatal error, or empty on success.
         * @return True when the file has a valid AST.
         */
        bool parse_file(core::FileID id, std::string &error);

        /**
         * @brief Lowers and optionally verifies one parsed file.
         *
         * @param[in] id Source file ID.
         * @param[out] error First fatal error, or empty on success.
         * @return True when CIR exists and verification succeeded.
         */
        bool lower_file(core::FileID id, std::string &error);

        /**
         * @brief Parses, resolves imports, lowers, and verifies one file.
         *
         * The transitive import closure is parsed before lowering. Files are
         * lowered in dependency order, so imported symbols are available
         * before their importers.
         *
         * @param[in] id Source file ID.
         * @param[out] error First fatal error, or empty on success.
         * @return True when the file and its dependencies verified.
         */
        bool compile_file(core::FileID id, std::string &error);

        /**
         * @brief Compiles every root and its transitive imports.
         *
         * @param[out] error First fatal error, or empty on success.
         * @return True when all roots verified and no diagnostic error was
         *         reported.
         */
        bool compile_all(std::string &error);

        /**
         * @brief Resolves a file's import spellings into source IDs.
         *
         * Resolution first consults the owning module's explicit import
         * table, then searches the importer's directory and the module's
         * search directories. Imported files are registered in the importing
         * module and recorded in the intern pool's dependency graph.
         *
         * @param[in] id Importing source file.
         * @param[out] error Newline-separated resolution errors, if any.
         * @return Resolved dependency IDs in source order.
         */
        std::vector<core::FileID> resolve_imports(core::FileID id,
                                                  std::string &error);

        /**
         * @brief Marks a file and all transitive dependents dirty.
         *
         * The invalidated file returns to `Loaded`; dependents that had
         * parsed or lowered state return to `Parsed` so their imports remain
         * inspectable but their CIR is rebuilt.
         *
         * @param[in] id File whose contents changed.
         */
        void invalidate(core::FileID id);

        // ---- dependency ordering -----------------------------------------
        /**
         * @brief Returns files in dependency-first order.
         *
         * @param[in] roots Starting files; empty means every root, falling
         *        back to every registered file when no roots are marked.
         * @return Topological order with dependencies before users.
         */
        [[nodiscard]] std::vector<core::FileID>
        topological_order(const std::vector<core::FileID> &roots = {}) const;

        /**
         * @brief Detects an import cycle.
         *
         * @param[out] cycle Optional cycle path; when detected it begins and
         *        ends with the same file.
         * @return True when a cycle exists.
         */
        [[nodiscard]] bool has_cycle(std::vector<core::FileID> *cycle = nullptr) const;

        /// @brief Returns true when every root is verified and no file failed.
        [[nodiscard]] bool all_ok() const;

        // ---- diagnostics --------------------------------------------------
        /**
         * @brief Reports a diagnostic for a file.
         *
         * The diagnostic is appended to `File::diagnostics` (when recording
         * is enabled) and submitted to the shared diagnostic engine.
         *
         * @param[in] id File the diagnostic belongs to.
         * @param[in] diagnostic Fully materialized diagnostic.
         */
        void report(core::FileID id, diag::Diagnostic diagnostic);

        // ---- housekeeping -------------------------------------------------
        /**
         * @brief Removes all file and module state.
         *
         * The shared source manager and intern pool are left intact; the
         * owning `Compilation` clears them explicitly when appropriate.
         */
        void clear();

    private:
        /**
         * @brief Looks up a file by ID while `mutex_` is held.
         *
         * @param[in] id File ID.
         * @return File state, or null when unknown.
         */
        [[nodiscard]] File *find_unlocked(core::FileID id) const;
        /**
         * @brief Looks up a file by normalized path while `mutex_` is held.
         *
         * @param[in] path Normalized path.
         * @return File state, or null when unknown.
         */
        [[nodiscard]] File *find_unlocked(std::string_view path) const;
        /**
         * @brief Inserts a file record for an already-registered source.
         *
         * @param[in] id Source ID.
         * @param[in] is_root True for a top-level input.
         * @param[in] module Owning module; null selects the default module.
         * @return The source ID, or `INVALID_FILE_ID` on failure.
         */
        core::FileID register_file(core::FileID id, bool is_root, Module *module);
        /**
         * @brief Returns the default module, creating it on demand.
         *
         * @param[in] is_root True to mark the created module as a root.
         * @return Default module reference.
         */
        [[nodiscard]] Module &default_module(bool is_root);
        /**
         * @brief Parses a root and its transitive import closure.
         *
         * @param[in] root Root file.
         * @param[out] order Dependency-first file order.
         * @param[out] error First parse/resolution error, or empty.
         * @return True when the whole closure parsed.
         */
        bool parse_import_closure(core::FileID root, std::vector<core::FileID> &order,
                                  std::string &error);
        /**
         * @brief Resets a file to the `Loaded` state before parsing.
         *
         * @param[in,out] file File to reset.
         */
        void clear_file_for_parse(File &file);
        /**
         * @brief Fills path, stat, and revision metadata from the source store.
         *
         * @param[in,out] file File to populate.
         */
        void populate_file_metadata(File &file);
        /**
         * @brief Converts AST parse errors into rich file diagnostics.
         *
         * @param[in,out] file File receiving diagnostics.
         * @param[out] error First error summary, or empty.
         */
        void report_parse_errors(File &file, std::string &error);
        /**
         * @brief Appends and reports a diagnostic while the file lock is held.
         *
         * @param[in,out] file File receiving the diagnostic.
         * @param[in] diagnostic Diagnostic to record.
         */
        void report_locked(File &file, diag::Diagnostic diagnostic);
        /**
         * @brief Computes the FNV-1a hash used for incremental invalidation.
         *
         * @param[in] text Source bytes.
         * @return 64-bit hash.
         */
        [[nodiscard]] static std::uint64_t hash_source(std::string_view text);

        std::shared_ptr<core::SourceManager> sources_; ///< Borrowed source store.
        std::shared_ptr<support::InternPool> pool_; ///< Borrowed intern/dependency store.
        std::shared_ptr<diag::DiagnosticEngine> diagnostics_; ///< Borrowed diagnostic sink.
        Options options_; ///< Active front-end policy.

        mutable std::mutex mutex_; ///< Guards the file/module tables below.
        std::unordered_map<core::FileID, std::unique_ptr<File>> files_; ///< Stable file states.
        std::vector<core::FileID> order_; ///< File registration order.
        std::vector<std::unique_ptr<Module>> modules_; ///< Stable module storage.
        std::unordered_map<std::string, Module *> module_index_; ///< Name to module lookup.
    };

} // namespace cora

#endif // CORA_SUPPORT_COMPUNIT_H
