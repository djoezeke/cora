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

namespace cora::driver
{

    /// Lifecycle of one source file inside a compilation unit.
    enum class UnitStatus : std::uint8_t
    {
        Unloaded,
        Loaded,
        Parsed,
        Lowered,
        Verified,
        Failed,
    };

    [[nodiscard]] const char *unit_status_name(UnitStatus status) noexcept;

    /// Per-file state. This mirrors the role of a Zig `Zcu.File`: it owns the
    /// source identity, the parsed AST, the lowered CIR, the import list, and
    /// the diagnostics produced while processing the file.
    struct FileState
    {
        core::FileID id = core::INVALID_FILE_ID;
        std::string path;
        UnitStatus status = UnitStatus::Unloaded;
        bool is_root = false;
        bool dirty = false;
        std::uint64_t revision = 0;

        ast::AST ast;
        cir::CIR cir;

        /// Resolved file dependencies.
        std::vector<core::FileID> imports;
        /// Import spellings as written in the source, in declaration order.
        std::vector<std::string> import_names;
        /// Symbol-level dependencies discovered while lowering.
        std::vector<support::SymbolId> dependencies;
        /// Human-readable diagnostics accumulated for this file.
        std::vector<std::string> diagnostics;
        std::string error;

        mutable std::mutex mutex;

        [[nodiscard]] bool has_tree() const noexcept
        {
            return status == UnitStatus::Parsed || status == UnitStatus::Lowered ||
                   status == UnitStatus::Verified;
        }
        [[nodiscard]] bool has_cir() const noexcept
        {
            return status == UnitStatus::Lowered || status == UnitStatus::Verified;
        }
        [[nodiscard]] bool failed() const noexcept
        {
            return status == UnitStatus::Failed;
        }
    };

    /// A compilation unit: the shared source manager and intern pool plus one
    /// `FileState` for every source file participating in the build.
    class Unit
    {
    public:
        explicit Unit(std::shared_ptr<core::SourceManager> sources = nullptr,
                      std::shared_ptr<support::InternPool> pool = nullptr);
        Unit(const Unit &) = delete;
        Unit &operator=(const Unit &) = delete;

        [[nodiscard]] const std::shared_ptr<core::SourceManager> &
        source_manager() const noexcept
        {
            return sources_;
        }
        [[nodiscard]] const std::shared_ptr<support::InternPool> &pool() const noexcept
        {
            return pool_;
        }

        // ---- file registration -------------------------------------------
        core::FileID add_virtual_file(std::string path, std::string content,
                                      bool is_root = false);
        core::FileID add_file(std::string path, bool is_root = false);
        [[nodiscard]] FileState *get(core::FileID id);
        [[nodiscard]] const FileState *get(core::FileID id) const;
        [[nodiscard]] FileState *get(std::string_view path);
        [[nodiscard]] std::vector<core::FileID> files() const;
        [[nodiscard]] std::vector<core::FileID> roots() const;
        [[nodiscard]] std::size_t size() const;

        // ---- phases -------------------------------------------------------
        /// Lex and parse one file. Idempotent until `invalidate` is called.
        bool parse_file(core::FileID id, std::string &error);
        /// Lower and verify one parsed file.
        bool lower_file(core::FileID id, std::string &error);
        /// Parse, lower, and verify in one call.
        bool compile_file(core::FileID id, std::string &error);

        /// Resolve import spellings to files that are already registered or
        /// can be loaded from disk. Returns the resolved dependency list.
        std::vector<core::FileID> resolve_imports(core::FileID id,
                                                  std::string &error);

        /// Mark a file and its transitive dependents dirty.
        void invalidate(core::FileID id);

        // ---- dependency ordering -----------------------------------------
        [[nodiscard]] std::vector<core::FileID>
        topological_order(const std::vector<core::FileID> &roots = {}) const;
        [[nodiscard]] bool has_cycle(std::vector<core::FileID> *cycle = nullptr) const;

        [[nodiscard]] bool all_ok() const;
        void clear();

    private:
        [[nodiscard]] FileState *find_unlocked(core::FileID id) const;
        [[nodiscard]] FileState *find_unlocked(std::string_view path) const;
        core::FileID register_file(core::FileID id, bool is_root);

        std::shared_ptr<core::SourceManager> sources_;
        std::shared_ptr<support::InternPool> pool_;

        mutable std::mutex mutex_;
        std::unordered_map<core::FileID, std::unique_ptr<FileState>> files_;
        std::vector<core::FileID> order_;
    };

} // namespace cora::driver

#endif // CORA_DRIVER_UNIT_H
