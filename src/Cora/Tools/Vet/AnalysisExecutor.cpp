/**
 * @file AnalysisExecutor.cpp
 * @brief Implements parallel execution of the tiered analysis plan.
 */
#include <Cora/Tools/Vet/AnalysisContext.h>
#include <Cora/Tools/Vet/AnalysisExecutor.h>
#include <Cora/Tools/Vet/AnalysisRegistry.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <utility>
#include <vector>

namespace cora::vet {
namespace {

void remapFile(std::vector<Finding>& findings, core::FileID file_id) {
    for (Finding& finding : findings) {
        finding.file_id = file_id;
    }
}

struct Counters {
    std::atomic<std::size_t> file_tasks{0};
    std::atomic<std::size_t> nav_tasks{0};
    std::atomic<std::size_t> air_tasks{0};
    std::atomic<std::size_t> cache_hits{0};
    std::atomic<std::size_t> cache_misses{0};
    std::atomic<std::size_t> rules_invoked{0};
    std::atomic<std::size_t> findings{0};
};

ExecutionStats snapshot(const Counters& counters) {
    ExecutionStats stats;
    stats.file_tasks = counters.file_tasks.load(std::memory_order_relaxed);
    stats.nav_tasks = counters.nav_tasks.load(std::memory_order_relaxed);
    stats.air_tasks = counters.air_tasks.load(std::memory_order_relaxed);
    stats.cache_hits = counters.cache_hits.load(std::memory_order_relaxed);
    stats.cache_misses = counters.cache_misses.load(std::memory_order_relaxed);
    stats.rules_invoked =
        counters.rules_invoked.load(std::memory_order_relaxed);
    stats.findings = counters.findings.load(std::memory_order_relaxed);
    return stats;
}

ExecutionStats runPlan(const AnalysisPlan& plan, AnalysisSession& session,
                       AnalysisDatabase& database, core::WorkerPool* pool,
                       bool parallel) {
    Counters counters;
    std::vector<std::function<void()>> tasks;
    tasks.reserve(plan.total_tasks());

    // ---- Tier 1: fused per-file AST walk --------------------------------
    for (const FileAnalysisTask& task : plan.files) {
        tasks.push_back([&, task] {
            counters.file_tasks.fetch_add(1, std::memory_order_relaxed);
            if (task.file == nullptr || task.file->ast == nullptr) {
                return;
            }
            const core::FileID file_id = task.file->file_id;
            if (task.cache_hit) {
                counters.cache_hits.fetch_add(1, std::memory_order_relaxed);
                std::vector<Finding> cached = task.cached_findings;
                remapFile(cached, file_id);
                counters.findings.fetch_add(cached.size(),
                                            std::memory_order_relaxed);
                session.report_all(cached);
                return;
            }
            counters.cache_misses.fetch_add(1, std::memory_order_relaxed);
            PerThread& scratch = session.per_thread();
            const std::size_t before = scratch.findings.size();
            AnalysisContext context(session, *task.file, task.cache_key.pass);

            NodeInterestMask combined_mask = 0;
            std::vector<std::pair<const AnalysisRule*, NodeInterestMask>> rules;
            rules.reserve(task.rules.size());
            for (const SelectedRule& selected : task.rules) {
                if (selected.rule == nullptr) {
                    continue;
                }
                const NodeInterestMask mask =
                    selected.rule->node_interest_mask();
                if (mask == 0) {
                    continue;
                }
                combined_mask |= mask;
                rules.emplace_back(selected.rule, mask);
            }

            const ast::AST& ast = *task.file->ast;
            if (combined_mask != 0) {
                for (ast::NodeIndex node = 0;
                     node < static_cast<ast::NodeIndex>(ast.nodeCount());
                     ++node) {
                    const NodeInterestMask bit = nodeTagBit(ast.tag(node));
                    if (bit == 0 || (combined_mask & bit) == 0) {
                        continue;
                    }
                    for (const auto& [rule, mask] : rules) {
                        if ((mask & bit) == 0) {
                            continue;
                        }
                        counters.rules_invoked.fetch_add(
                            1, std::memory_order_relaxed);
                        rule->run_ast(context, node);
                    }
                }
            }

            PerThread& done = session.per_thread();
            std::vector<Finding> produced(
                done.findings.begin() + static_cast<std::ptrdiff_t>(before),
                done.findings.end());
            counters.findings.fetch_add(produced.size(),
                                        std::memory_order_relaxed);
            CachedResult cached;
            cached.findings = produced;
            database.store(task.cache_key, std::move(cached));
        });
    }

    // ---- Tier 2: per-declaration Sema rules -----------------------------
    for (const NavAnalysisTask& task : plan.navs) {
        tasks.push_back([&, task] {
            counters.nav_tasks.fetch_add(1, std::memory_order_relaxed);
            const NavView* nav = session.nav(task.nav);
            if (nav == nullptr) {
                return;
            }
            const SessionFile* file = session.file(nav->file_id);
            if (file == nullptr) {
                return;
            }
            if (task.cache_hit) {
                counters.cache_hits.fetch_add(1, std::memory_order_relaxed);
                std::vector<Finding> cached = task.cached_findings;
                remapFile(cached, nav->file_id);
                counters.findings.fetch_add(cached.size(),
                                            std::memory_order_relaxed);
                session.report_all(cached);
                return;
            }
            counters.cache_misses.fetch_add(1, std::memory_order_relaxed);
            PerThread& scratch = session.per_thread();
            const std::size_t before = scratch.findings.size();
            AnalysisContext context(session, *file, task.cache_key.pass,
                                    task.nav);
            for (const SelectedRule& selected : task.rules) {
                if (selected.rule == nullptr) {
                    continue;
                }
                counters.rules_invoked.fetch_add(1,
                                                 std::memory_order_relaxed);
                selected.rule->run_sema(context, task.nav);
            }
            PerThread& done = session.per_thread();
            std::vector<Finding> produced(
                done.findings.begin() + static_cast<std::ptrdiff_t>(before),
                done.findings.end());
            counters.findings.fetch_add(produced.size(),
                                        std::memory_order_relaxed);
            CachedResult cached;
            cached.findings = produced;
            database.store(task.cache_key, std::move(cached));
        });
    }

    // ---- Tier 3: per-function AIR rules ---------------------------------
    for (const AirFunctionTask& task : plan.air_functions) {
        tasks.push_back([&, task] {
            counters.air_tasks.fetch_add(1, std::memory_order_relaxed);
            const NavView* nav = session.nav(task.nav);
            const air::Module* air = session.air_module();
            if (nav == nullptr || air == nullptr ||
                task.function_index >= air->functions.size()) {
                return;
            }
            const SessionFile* file = session.file(nav->file_id);
            if (file == nullptr) {
                return;
            }
            if (task.cache_hit) {
                counters.cache_hits.fetch_add(1, std::memory_order_relaxed);
                std::vector<Finding> cached = task.cached_findings;
                remapFile(cached, nav->file_id);
                counters.findings.fetch_add(cached.size(),
                                            std::memory_order_relaxed);
                session.report_all(cached);
                return;
            }
            counters.cache_misses.fetch_add(1, std::memory_order_relaxed);
            PerThread& scratch = session.per_thread();
            const std::size_t before = scratch.findings.size();
            AnalysisContext context(session, *file, task.cache_key.pass,
                                    task.nav, task.function_index);
            for (const SelectedRule& selected : task.rules) {
                if (selected.rule == nullptr) {
                    continue;
                }
                counters.rules_invoked.fetch_add(1,
                                                 std::memory_order_relaxed);
                selected.rule->run_air(context, task.nav, *air);
            }
            PerThread& done = session.per_thread();
            std::vector<Finding> produced(
                done.findings.begin() + static_cast<std::ptrdiff_t>(before),
                done.findings.end());
            counters.findings.fetch_add(produced.size(),
                                        std::memory_order_relaxed);
            CachedResult cached;
            cached.findings = produced;
            database.store(task.cache_key, std::move(cached));
        });
    }

    if (parallel && pool != nullptr && pool->worker_count() > 1) {
        for (auto& task : tasks) {
            pool->submit(std::move(task));
        }
        pool->wait_idle();
    } else {
        for (auto& task : tasks) {
            task();
        }
    }
    return snapshot(counters);
}

}  // namespace

AnalysisExecutor::AnalysisExecutor(core::WorkerPool* pool) : pool_(pool) {}

ExecutionStats AnalysisExecutor::execute(const AnalysisPlan& plan,
                                         AnalysisSession& session,
                                         AnalysisDatabase& database) const {
    return runPlan(plan, session, database, pool_, pool_ != nullptr);
}

ExecutionStats AnalysisExecutor::execute_serial(const AnalysisPlan& plan,
                                                AnalysisSession& session,
                                                AnalysisDatabase& database) const {
    return runPlan(plan, session, database, nullptr, false);
}

ExecutionStats AnalysisExecutor::run_pipeline(
    AnalysisSession& session, std::size_t jobs,
    const AnalysisRegistry* registry) {
    AnalysisRegistry local_registry;
    if (registry == nullptr) {
        register_builtin_rules(local_registry);
        registry = &local_registry;
    }
    AnalysisManager manager(*registry, session.config(), session.database());
    const AnalysisPlan plan = manager.build_plan(session);
    std::size_t effective = jobs;
    if (effective == 0) {
        effective = session.config().max_jobs();
    }
    if (effective == 0) {
        effective = session.worker_count();
    }
    if (effective == 0) {
        effective = core::WorkerPool::default_worker_count();
    }
    if (effective <= 1) {
        AnalysisExecutor executor;
        return executor.execute_serial(plan, session, session.database());
    }
    core::WorkerPool pool(effective);
    AnalysisExecutor executor(&pool);
    return executor.execute(plan, session, session.database());
}

}  // namespace cora::vet
