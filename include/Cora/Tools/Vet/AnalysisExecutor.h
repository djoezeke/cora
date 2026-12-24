/**
 * @file AnalysisExecutor.h
 * @brief Parallel execution of an analysis plan with fused SoA AST walking.
 */
#ifndef CORA_TOOLS_VET_ANALYSIS_EXECUTOR_H
#define CORA_TOOLS_VET_ANALYSIS_EXECUTOR_H

#include <Cora/Core/ThreadPool.h>
#include <Cora/Tools/Vet/AnalysisDatabase.h>
#include <Cora/Tools/Vet/AnalysisManager.h>
#include <Cora/Tools/Vet/AnalysisSession.h>

#include <cstddef>
#include <cstdint>

namespace cora::vet {

/// @brief Counters describing one executor run.
struct ExecutionStats {
    std::size_t file_tasks = 0;
    std::size_t nav_tasks = 0;
    std::size_t air_tasks = 0;
    std::size_t cache_hits = 0;
    std::size_t cache_misses = 0;
    std::size_t rules_invoked = 0;
    std::size_t findings = 0;
};

/// @brief Executes Tier 1, 2, and 3 tasks on Cora's worker pool.
class AnalysisExecutor {
   public:
    explicit AnalysisExecutor(core::WorkerPool* pool = nullptr);

    /// @brief Executes `plan`, appending findings to `session`.
    ExecutionStats execute(const AnalysisPlan& plan, AnalysisSession& session,
                           AnalysisDatabase& database) const;

    /// @brief Executes `plan` serially for deterministic tests.
    ExecutionStats execute_serial(const AnalysisPlan& plan,
                                  AnalysisSession& session,
                                  AnalysisDatabase& database) const;

    /// @brief Runs registered built-ins through a session using `jobs` workers.
    [[nodiscard]] static ExecutionStats run_pipeline(
        AnalysisSession& session, std::size_t jobs = 0,
        const AnalysisRegistry* registry = nullptr);

   private:
    core::WorkerPool* pool_ = nullptr;
};

}  // namespace cora::vet

#endif  // CORA_TOOLS_VET_ANALYSIS_EXECUTOR_H
