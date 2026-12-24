/**
 * @file AnalysisSession.h
 * @brief Per-compilation mutable analysis state: bound source files, per-thread
 *        scratch arenas, finding buffers, and navigation entries.
 */
#ifndef CORA_TOOLS_VET_ANALYSIS_SESSION_H
#define CORA_TOOLS_VET_ANALYSIS_SESSION_H

#include <Cora/Core/SourceManager.h>
#include <Cora/Tools/Vet/AnalysisConfig.h>
#include <Cora/Tools/Vet/AnalysisDatabase.h>
#include <Cora/Tools/Vet/AnalysisRule.h>
#include <Cora/AST/AST.h>
#include <Cora/AIR/AIR.h>
#include <Cora/CIR/CIR.h>
#include <Cora/Sema/Sema.h>
#include <Cora/Support/InternPool.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

namespace cora::vet {

/// @brief One top-level declaration exposed to Tier 2/3 rules.
struct NavView {
    NavIndex index = INVALID_NAV;
    std::uint32_t unit_index = 0;
    std::uint32_t decl_index = 0;
    ast::NodeIndex node = ast::Node::Null;
    ast::NodeIndex node_begin = ast::Node::Null;
    ast::NodeIndex node_end = ast::Node::Null;
    core::FileID file_id = core::INVALID_FILE_ID;
    std::string name;
    ByteRange range{};
};

/// @brief A source unit bound to an analysis session.
struct SessionFile {
    core::FileID file_id = core::INVALID_FILE_ID;
    std::string path;
    std::uint32_t module_index = 0;
    std::string module_name;
    ContentHash content_hash{};
    const ast::AST* ast = nullptr;
    const cir::Module* cir = nullptr;
    std::vector<NavIndex> navs;
    /// @brief Map from CIR declaration index to session NavIndex.
    std::vector<NavIndex> cir_decl_navs;
};

/// @brief Per-thread scratch storage and finding accumulator.
struct PerThread {
    std::vector<std::byte> arena;
    std::size_t arena_used = 0;
    std::vector<Finding> findings;
    std::vector<std::pair<std::string, std::string>> facts;

    PerThread() : arena(4096) {}

    /// @brief Bump-allocates `count` uninitialized objects from the scratch arena.
    template <typename T>
    [[nodiscard]] T* allocate(std::size_t count = 1) {
        const std::size_t alignment = alignof(T) < alignof(std::max_align_t)
                                          ? alignof(std::max_align_t)
                                          : alignof(T);
        const std::size_t bytes = sizeof(T) * count;
        const std::size_t aligned =
            (arena_used + alignment - 1) & ~(alignment - 1);
        if (aligned + bytes > arena.size()) {
            const std::size_t wanted = aligned + bytes + arena.size();
            arena.resize(wanted > 4096 ? wanted : 8192);
        }
        void* ptr = arena.data() + aligned;
        arena_used = aligned + bytes;
        return static_cast<T*>(ptr);
    }

    /// @brief Resets only the scratch arena, preserving accumulated findings.
    void reset_arena() noexcept { arena_used = 0; }

    /// @brief Clears the finding buffer for this thread.
    void clear_findings() noexcept { findings.clear(); }
};

/// @brief Mutable analysis state for one compilation.
class AnalysisSession {
   public:
    AnalysisSession(const AnalysisConfig& config, AnalysisDatabase& database);
    ~AnalysisSession();

    AnalysisSession(const AnalysisSession&) = delete;
    AnalysisSession& operator=(const AnalysisSession&) = delete;

    // ---- binding ---------------------------------------------------------
    /// @brief Registers source text in the session SourceManager.
    [[nodiscard]] core::FileID register_source(std::string path,
                                               std::string source);

    /// @brief Adds a parsed unit to the session.
    [[nodiscard]] core::FileID add_unit(std::string path, std::string source,
                                        const ast::AST* ast,
                                        const cir::Module* cir = nullptr,
                                        std::uint32_t module_index = 0,
                                        std::string module_name = {});

    /// @brief Adds a parsed file and derives its SourceManager content from AST.
    [[nodiscard]] core::FileID add_unit(std::string path, const ast::AST& ast,
                                        const cir::Module* cir = nullptr,
                                        std::uint32_t module_index = 0);

    /// @brief Binds a compilation-like object providing `orderedUnits()`,
    ///        `analysis()`, `pool()`, and optional `workerCount()`.
    template <typename CompilationLike>
    void bind_compilation(const CompilationLike& compilation) {
        const auto& analysis = compilation.analysis();
        set_air_module(&analysis.module);
        set_sema_diagnostics(&analysis.diagnostics);
        set_intern_pool(&compilation.pool());
        if constexpr (requires { compilation.workerCount(); }) {
            worker_count_ = static_cast<std::uint32_t>(compilation.workerCount());
        }
        const auto& units = compilation.orderedUnits();
        for (std::size_t index = 0; index < units.size(); ++index) {
            const auto* unit = units[index];
            if (unit == nullptr) {
                continue;
            }
            (void)add_unit(unit->path, unit->source, &unit->ast, &unit->cir,
                           static_cast<std::uint32_t>(index),
                           unit->module_name);
        }
    }

    /// @brief Rebuilds navigation entries from all bound AST declaration lists.
    void rebuild_navigation();

    /// @brief Sets the whole-program AIR module.
    void set_air_module(const air::Module* module) noexcept { air_ = module; }
    /// @brief Sets semantic-analysis diagnostics.
    void set_sema_diagnostics(
        const std::vector<sema::Diagnostic>* diagnostics) noexcept {
        sema_diagnostics_ = diagnostics;
    }
    /// @brief Sets the shared intern pool.
    void set_intern_pool(const support::InternPool* pool) noexcept {
        pool_ = pool;
    }

    // ---- accessors -------------------------------------------------------
    [[nodiscard]] const AnalysisConfig& config() const noexcept { return config_; }
    [[nodiscard]] AnalysisConfig& config() noexcept { return config_; }
    [[nodiscard]] AnalysisDatabase& database() noexcept { return database_; }
    [[nodiscard]] const AnalysisDatabase& database() const noexcept {
        return database_;
    }
    [[nodiscard]] core::SourceManager& sourceManager() noexcept {
        return sources_;
    }
    [[nodiscard]] const core::SourceManager& sourceManager() const noexcept {
        return sources_;
    }
    [[nodiscard]] std::vector<SessionFile>& files() noexcept { return files_; }
    [[nodiscard]] const std::vector<SessionFile>& files() const noexcept {
        return files_;
    }
    [[nodiscard]] SessionFile* file(core::FileID id);
    [[nodiscard]] const SessionFile* file(core::FileID id) const;
    [[nodiscard]] const std::vector<NavView>& navs() const noexcept {
        return navs_;
    }
    [[nodiscard]] const NavView* nav(NavIndex index) const noexcept;
    [[nodiscard]] const NavView* nav_for_cir_decl(std::uint32_t unit_index,
                                                  std::uint32_t cir_decl) const;
    [[nodiscard]] const air::Module* air_module() const noexcept { return air_; }
    [[nodiscard]] const std::vector<sema::Diagnostic>* sema_diagnostics()
        const noexcept {
        return sema_diagnostics_;
    }
    [[nodiscard]] const support::InternPool* intern_pool() const noexcept {
        return pool_;
    }
    [[nodiscard]] std::uint32_t worker_count() const noexcept {
        return worker_count_;
    }
    void set_worker_count(std::uint32_t count) noexcept {
        worker_count_ = count;
    }

    // ---- per-thread state ------------------------------------------------
    [[nodiscard]] PerThread& per_thread();
    [[nodiscard]] const std::vector<std::unique_ptr<PerThread>>& threads()
        const noexcept {
        return threads_;
    }

    /// @brief Appends a finding to the current thread's accumulator.
    void report(Finding finding);
    /// @brief Appends cached findings to the current thread's accumulator.
    void report_all(const std::vector<Finding>& findings);
    /// @brief Returns all findings collected across worker threads.
    [[nodiscard]] std::vector<Finding> collect_findings() const;
    /// @brief Clears all per-thread finding buffers and scratch arenas.
    void clear_findings();
    /// @brief Returns the current thread slot index.
    [[nodiscard]] std::size_t current_thread_slot();

   private:
    AnalysisConfig config_;
    AnalysisDatabase& database_;
    core::SourceManager sources_;
    std::vector<SessionFile> files_;
    std::vector<NavView> navs_;
    const air::Module* air_ = nullptr;
    const std::vector<sema::Diagnostic>* sema_diagnostics_ = nullptr;
    const support::InternPool* pool_ = nullptr;
    std::uint32_t worker_count_ = 0;

    mutable std::mutex thread_mutex_;
    std::unordered_map<std::thread::id, std::size_t> thread_slots_;
    std::vector<std::unique_ptr<PerThread>> threads_;
};

}  // namespace cora::vet

#endif  // CORA_TOOLS_VET_ANALYSIS_SESSION_H
