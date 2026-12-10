/**
 * @file Unit.h
 * @brief Defines the legacy per-file compilation unit used by the CLI driver:
 *        file registration, phase transitions, import resolution, and
 *        dependency ordering.
 *
 * `Unit` is the predecessor of `CompUnit` and remains the state machine behind
 * `Driver::run`. It borrows a `SourceManager` and `InternPool`, owns one
 * `FileState` per source file, and serializes every table mutation with its
 * own mutex. New embedders should prefer `Compilation`/`CompUnit`; both expose
 * the same phase model with richer diagnostics and modules.
 */
#ifndef CORA_DRIVER_UNIT_H
#define CORA_DRIVER_UNIT_H

#include <Cora/AST/AST.h>
#include <Cora/CIR/CIR.h>
#include <Cora/Support/InternPool.h>
#include <Cora/Support/SourceManager.h>

#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

/** @brief Command-line driver and parallel job scheduling. */
namespace cora::driver
{

    /**
     * @brief Lifecycle of one source file inside a compilation unit.
     *
     * Files advance `Unloaded -> Loaded -> Parsed -> Lowered -> Verified`;
     * any phase may instead transition to `Failed`, which is cleared by
     * `Unit::invalidate` or by replacing the file contents.
     */
    enum class UnitStatus : std::uint8_t
    {
        Unloaded, ///< No source buffer has been loaded.
        Loaded,   ///< Source text is available.
        Parsed,   ///< An AST exists for the current revision.
        Lowered,  ///< CIR exists but has not been verified.
        Verified, ///< CIR exists and passed verification.
        Failed,   ///< The current revision hit an error.
    };

    /**
     * @brief Returns a stable lowercase name for `status`.
     *
     * @param[in] status File status.
     * @return Static name such as `"parsed"` or `"failed"`.
     */
    [[nodiscard]] const char *unit_status_name(UnitStatus status) noexcept;

    /**
     * @brief Per-file state owned by a `Unit`.
     *
     * The structure mirrors the role of a Zig `Zcu.File`: it owns the source
     * identity, parsed AST, lowered CIR, import lists, and diagnostics. `mutex`
     * guards every mutable field; callers that read state outside a `Unit`
     * method must hold it.
     */
    struct FileState
    {
        core::FileID id = core::INVALID_FILE_ID; ///< Stable source identity.
        std::string path;                        ///< Normalized filesystem path.
        UnitStatus status = UnitStatus::Unloaded; ///< Current phase.
        bool is_root = false;                    ///< True for top-level inputs.
        bool dirty = false;                      ///< Needs reparse or re-lower.
        std::uint64_t revision = 0;              ///< Successful phase count.

        ast::AST ast; ///< Parsed syntax tree for this revision.
        cir::CIR cir; ///< Lowered representation for this revision.

        std::vector<core::FileID> imports; ///< Resolved dependency files.
        std::vector<std::string> import_names; ///< Import spellings in source order.
        std::vector<support::SymbolId> dependencies; ///< Symbol-level dependencies.
        std::vector<std::string> diagnostics; ///< Human-readable diagnostics.
        std::string error; ///< First fatal error message.

        mutable std::mutex mutex; ///< Guards every mutable field above.

        /// @brief Returns true when a valid AST exists for this revision.
        [[nodiscard]] bool has_tree() const noexcept
        {
            return status == UnitStatus::Parsed || status == UnitStatus::Lowered ||
                   status == UnitStatus::Verified;
        }
        /// @brief Returns true when CIR exists for this revision.
        [[nodiscard]] bool has_cir() const noexcept
        {
            return status == UnitStatus::Lowered || status == UnitStatus::Verified;
        }
        /// @brief Returns true when the current revision failed.
        [[nodiscard]] bool failed() const noexcept
        {
            return status == UnitStatus::Failed;
        }
    };

    /**
     * @brief Legacy compilation unit over shared source and intern services.
     *
     * A `Unit` owns one `FileState` per registered source. It is non-copyable
     * because file states are stored through `std::unique_ptr` and returned as
     * borrowed raw pointers. Public methods lock `mutex_` while touching the
     * file table; per-file phase work is serialized by `FileState::mutex`.
     */
    class Unit
    {
    public:
        /**
         * @brief Creates a unit over the supplied shared services.
         *
         * Null service pointers cause a fresh instance to be allocated and
         * owned by the unit.
         *
         * @param[in] sources Source manager to borrow.
         * @param[in] pool Canonical intern pool to borrow.
         */
        explicit Unit(std::shared_ptr<core::SourceManager> sources = nullptr,
                      std::shared_ptr<support::InternPool> pool = nullptr);
        Unit(const Unit &) = delete; ///< Owns per-file state; not copyable.
        Unit &operator=(const Unit &) = delete; ///< Owns per-file state; not copyable.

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

        // ---- file registration -------------------------------------------
        /**
         * @brief Registers an in-memory source buffer.
         *
         * @param[in] path Logical path used for diagnostics and imports.
         * @param[in] content Source text.
         * @param[in] is_root Mark the file as a top-level input.
         * @return File ID, or `INVALID_FILE_ID` on failure.
         */
        core::FileID add_virtual_file(std::string path, std::string content,
                                      bool is_root = false);
        /**
         * @brief Loads a file from disk and registers it.
         *
         * @param[in] path Filesystem path.
         * @param[in] is_root Mark the file as a top-level input.
         * @return File ID, or `INVALID_FILE_ID` when reading fails.
         */
        core::FileID add_file(std::string path, bool is_root = false);
        /// @brief Returns the file state for `id`, or `nullptr`.
        [[nodiscard]] FileState *get(core::FileID id);
        /// @brief Returns the file state for `id`, or `nullptr`.
        [[nodiscard]] const FileState *get(core::FileID id) const;
        /// @brief Returns the file state for a normalized path, or `nullptr`.
        [[nodiscard]] FileState *get(std::string_view path);
        /// @brief Returns every registered file in registration order.
        [[nodiscard]] std::vector<core::FileID> files() const;
        /// @brief Returns every root input in registration order.
        [[nodiscard]] std::vector<core::FileID> roots() const;
        /// @brief Returns the number of registered files.
        [[nodiscard]] std::size_t size() const;

        // ---- phases -------------------------------------------------------
        /**
         * @brief Lexes and parses one file.
         *
         * Parsing is idempotent until the file is invalidated. Parse errors
         * leave the file in `Failed` and fill `error`.
         *
         * @param[in] id Source file ID.
         * @param[out] error First fatal error, or empty on success.
         * @return True when a valid AST was produced.
         */
        bool parse_file(core::FileID id, std::string &error);
        /**
         * @brief Lowers and verifies one parsed file.
         *
         * @param[in] id Source file ID.
         * @param[out] error First fatal error, or empty on success.
         * @return True when CIR exists and verification succeeded.
         */
        bool lower_file(core::FileID id, std::string &error);
        /**
         * @brief Parses, lowers, and verifies one file in sequence.
         *
         * @param[in] id Source file ID.
         * @param[out] error First fatal error, or empty on success.
         * @return True when the file reached `Verified`.
         */
        bool compile_file(core::FileID id, std::string &error);

        /**
         * @brief Resolves import spellings to registered or loadable files.
         *
         * Resolution searches the importer's directory and then each
         * additional search directory, loading the first matching candidate.
         *
         * @param[in] id Importing source file.
         * @param[out] error Newline-separated resolution errors, if any.
         * @return Resolved dependency IDs in source order.
         */
        std::vector<core::FileID> resolve_imports(core::FileID id,
                                                  std::string &error);

        /**
         * @brief Marks a file and its transitive dependents dirty.
         *
         * @param[in] id File whose contents changed.
         */
        void invalidate(core::FileID id);

        // ---- dependency ordering -----------------------------------------
        /**
         * @brief Returns files in dependency-first order.
         *
         * Back edges are skipped, so a cyclic graph yields a partial order
         * rather than an empty result; call `has_cycle` first when a complete
         * order is required.
         *
         * @param[in] roots Starting files; empty means every registered file.
         * @return Topological order with dependencies before users.
         */
        [[nodiscard]] std::vector<core::FileID>
        topological_order(const std::vector<core::FileID> &roots = {}) const;
        /**
         * @brief Detects an import cycle.
         *
         * @param[out] cycle Optional cycle path beginning and ending with the
         *        same file.
         * @return True when a cycle exists.
         */
        [[nodiscard]] bool has_cycle(std::vector<core::FileID> *cycle = nullptr) const;

        /// @brief Returns true when no file failed and every root is verified.
        [[nodiscard]] bool all_ok() const;
        /// @brief Removes all file state and clears the shared source/intern stores.
        void clear();

    private:
        /**
         * @brief Looks up a file by ID while `mutex_` is held.
         *
         * @param[in] id File ID.
         * @return File state, or null when unknown.
         */
        [[nodiscard]] FileState *find_unlocked(core::FileID id) const;
        /**
         * @brief Looks up a file by path while `mutex_` is held.
         *
         * @param[in] path Normalized path.
         * @return File state, or null when unknown.
         */
        [[nodiscard]] FileState *find_unlocked(std::string_view path) const;
        /**
         * @brief Inserts a record for an already-registered source ID.
         *
         * Existing records are reused and marked as roots when requested.
         *
         * @param[in] id Source ID.
         * @param[in] is_root True for a top-level input.
         * @return The supplied file ID.
         */
        core::FileID register_file(core::FileID id, bool is_root);

        std::shared_ptr<core::SourceManager> sources_; ///< Borrowed source store.
        std::shared_ptr<support::InternPool> pool_; ///< Borrowed intern/dependency store.

        mutable std::mutex mutex_; ///< Guards the file table and order below.
        std::unordered_map<core::FileID, std::unique_ptr<FileState>> files_; ///< Stable file states.
        std::vector<core::FileID> order_; ///< File registration order.
    };

} // namespace cora::driver

#endif // CORA_DRIVER_UNIT_H
