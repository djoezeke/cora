/**
 * @file Sema.cpp
 * @brief Implements the semantic-analysis coordinator and its pass pipeline.
 */
#include "Internal.h"
#include "AirBuildPass.h"
#include "CollectPass.h"
#include "ControlFlowPass.h"
#include "DefiniteInitPass.h"
#include "ImportPass.h"
#include "NamePass.h"
#include "TypeCheckPass.h"
#include "TypePass.h"
#include "ValidationPass.h"
#include <Cora/Core/ThreadPool.h>
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <mutex>
#include <string>
#include <utility>

namespace cora::sema {

using diag::DiagID;

std::size_t Result::errorCount() const noexcept {
    return static_cast<std::size_t>(std::ranges::count_if(
        diagnostics,
        [](const Diagnostic& d) { return d.severity == Severity::Error; }));
}

namespace {

/// @brief Per-task diagnostics and comptime recursion depth.
struct TaskContext {
    const Analyzer* analyzer = nullptr;  ///< Owning analyzer.
    std::vector<Diagnostic> diagnostics;  ///< Task-local diagnostics.
    std::uint32_t comptime_depth = 0;     ///< Nested comptime evaluations.
};

/// @brief Active task context for the current worker thread, if any.
thread_local TaskContext* t_task_context = nullptr;

/// @brief Functions whose bodies are currently being built on this thread.
///
/// A same-thread re-entry means the dependency chain has looped. Keeping the
/// whole stack lets both serial and parallel analysis report the cycle at the
/// same deterministic member instead of at whichever call edge happened to be
/// visited last.
thread_local std::vector<std::uint32_t> t_body_stack;

/// @brief Counts errors in a diagnostic vector.
[[nodiscard]] std::size_t countErrors(
    const std::vector<Diagnostic>& entries) {
    return static_cast<std::size_t>(std::ranges::count_if(
        entries,
        [](const Diagnostic& d) { return d.severity == Severity::Error; }));
}

/// @brief Returns the diagnostic sink for the current analyzer/thread.
[[nodiscard]] std::vector<Diagnostic>* diagnosticSink(Analyzer& analyzer) {
    if (t_task_context != nullptr && t_task_context->analyzer == &analyzer) {
        return &t_task_context->diagnostics;
    }
    return &analyzer.diagnostics;
}

}  // namespace

Analyzer::Analyzer(std::span<const SourceModule> input, InternPool& pool_ref,
                   const Options& opts)
    : pool(pool_ref), options(opts), modules(input) {}

// -----------------------------------------------------------------------
// Diagnostics
// -----------------------------------------------------------------------
void Analyzer::report(DiagID id, const Pos& pos, std::string message) {
    Diagnostic entry;
    entry.id = id;
    entry.severity =
        diag::diag_info(id).default_level == diag::DiagDefault::Error
            ? Severity::Error
            : Severity::Warning;
    entry.module = pos.module;
    entry.message = std::move(message);
    if (pos.module < modules.size() && modules[pos.module].cir != nullptr &&
        pos.chunk != cir::NO_DECL &&
        pos.chunk < modules[pos.module].cir->chunks.size()) {
        const cir::Module& source = *modules[pos.module].cir;
        const cir::Chunk& chunk = source.chunks[pos.chunk];
        const std::uint32_t offset =
            cir::isInstruction(pos.ref) && pos.ref < chunk.src.size()
                ? chunk.src[pos.ref]
                : 0;
        std::uint32_t line = 0;
        std::uint32_t column = 0;
        source.locate(chunk.decl_src_start, offset, line, column);
        entry.offset = chunk.decl_src_start + offset;
        entry.line = line + 1;
        entry.column = column + 1;
    }
    std::vector<Diagnostic>* sink = diagnosticSink(*this);
    const bool duplicate =
        std::ranges::any_of(*sink, [&](const Diagnostic& other) {
            return other.id == entry.id && other.module == entry.module &&
                   other.offset == entry.offset &&
                   other.message == entry.message;
        });
    if (!duplicate) {
        sink->push_back(std::move(entry));
    }
}

std::size_t Analyzer::errorCount() const {
    if (t_task_context != nullptr && t_task_context->analyzer == this) {
        return countErrors(t_task_context->diagnostics);
    }
    return countErrors(diagnostics);
}

std::uint32_t& Analyzer::activeDepth() {
    if (t_task_context != nullptr && t_task_context->analyzer == this) {
        return t_task_context->comptime_depth;
    }
    return comptime_depth;
}

void Analyzer::unsupported(const Pos& pos, std::string_view what) {
    error(DiagID::err_sema_unsupported, pos, std::string(what));
}

// -----------------------------------------------------------------------
// Small helpers
// -----------------------------------------------------------------------
std::optional<IntType> Analyzer::intType(TypeId type) const {
    const TypeKey& key = pool.type(type).key;
    if (key.tag != TypeTag::Int && key.tag != TypeTag::UInt) {
        return std::nullopt;
    }
    return IntType{key.bit_width, key.tag == TypeTag::Int};
}

cir::Ref Analyzer::functionInst(const cir::Chunk& chunk) {
    return !chunk.op.empty() && chunk.op.back() == cir::Op::Function
               ? static_cast<cir::Ref>(chunk.op.size() - 1)
               : cir::VOID_REF;
}

std::string_view Analyzer::text(const cir::Chunk& chunk, cir::StringRef ref,
                                std::uint32_t length) {
    const std::string_view whole = chunk.strings.at(ref);
    return length < whole.size() ? whole.substr(0, length) : whole;
}

Ctx Analyzer::contextOf(const DeclInfo& info) const {
    const cir::Module& source = *modules[info.module].cir;
    const cir::Decl& decl = source.decls[info.index];
    Ctx ctx;
    ctx.module = info.module;
    ctx.chunk_index = decl.chunk_index;
    ctx.chunk = &source.chunks[decl.chunk_index];
    return ctx;
}

// -----------------------------------------------------------------------
// Pass forwarding helpers
// -----------------------------------------------------------------------
Entity Analyzer::lookup(std::uint32_t module, std::string_view path) const {
    return names_pass != nullptr ? names_pass->lookup(module, path) : Entity{};
}

Entity Analyzer::lookupIn(std::uint32_t from, std::uint32_t module,
                          std::string_view name) const {
    return names_pass != nullptr
               ? names_pass->lookupIn(from, module, name)
               : Entity{};
}

Entity Analyzer::lookupMember(TypeId type, std::string_view name) const {
    return names_pass != nullptr ? names_pass->lookupMember(type, name)
                                 : Entity{};
}

std::uint32_t Analyzer::structDecl(TypeId type) const {
    const auto found = m_struct_decl.find(type);
    return found == m_struct_decl.end() ? air::c_no_id : found->second;
}

bool Analyzer::resolve(std::uint32_t decl, const Pos& from) {
    return types_pass != nullptr && types_pass->resolve(decl, from);
}

TypeId Analyzer::resolveType(const Ctx& ctx, cir::Ref ref,
                             bool allow_unsized) {
    return types_pass != nullptr
               ? types_pass->resolveType(ctx, ref, allow_unsized)
               : pool.error_type();
}

TypeId Analyzer::builtinType(std::string_view name) const {
    return types_pass != nullptr ? types_pass->builtinType(name) : 0;
}

const std::vector<ValueId>* Analyzer::structDefaults(TypeId type,
                                                     const Pos& from) {
    return types_pass != nullptr ? types_pass->structDefaults(type, from)
                                 : nullptr;
}

ValueId Analyzer::zeroValue(TypeId type) {
    return types_pass != nullptr ? types_pass->zeroValue(type) : 0;
}

// -----------------------------------------------------------------------
// Body coordination
// -----------------------------------------------------------------------
std::vector<std::uint32_t> Analyzer::waitCycleLocked(
    std::thread::id waiter, std::thread::id owner,
    std::uint32_t requested) const {
    std::vector<std::uint32_t> cycle;
    const std::size_t limit = m_body_state.size() + 2;
    const auto appendSlice = [&](std::uint32_t function) {
        std::uint32_t current = function;
        for (std::size_t step = 0; step < limit; ++step) {
            if (current >= m_body_state.size() ||
                m_body_state[current] != BodyStatus::Building) {
                return false;
            }
            cycle.push_back(current);
            const std::uint32_t child =
                current < m_body_child.size() ? m_body_child[current]
                                              : air::c_no_id;
            if (child == air::c_no_id) {
                return true;
            }
            current = child;
        }
        return false;
    };

    if (!appendSlice(requested)) {
        return {};
    }
    std::thread::id current_owner = owner;
    for (std::size_t step = 0; step < limit; ++step) {
        if (current_owner == waiter) {
            return cycle;
        }
        const auto waiting = m_waiting_on.find(current_owner);
        if (waiting == m_waiting_on.end()) {
            return {};
        }
        const std::uint32_t target = waiting->second;
        if (target >= m_body_state.size() ||
            m_body_state[target] != BodyStatus::Building) {
            return {};
        }
        current_owner = m_body_owner[target];
        if (!appendSlice(target)) {
            return {};
        }
    }
    return {};
}

void Analyzer::reportBodyCycle(const Pos& from,
                               std::vector<std::uint32_t> functions) {
    if (functions.empty()) {
        error(DiagID::err_dependency_loop, from, "function bodies");
        return;
    }
    // AIR function indices are fixed by the deterministic module/declaration
    // order, so the lowest index is the same member whether the cycle was
    // discovered by the serial stack or by a parallel wait-for chain.
    const std::uint32_t canonical =
        *std::ranges::min_element(functions);
    if (canonical >= function_decl.size() ||
        function_decl[canonical] >= decls.size()) {
        error(DiagID::err_dependency_loop, from, "function bodies");
        return;
    }
    const DeclInfo& info = decls[function_decl[canonical]];
    const cir::Decl& decl = modules[info.module].cir->decls[info.index];
    const cir::Chunk& chunk = modules[info.module].cir->chunks[decl.chunk_index];
    const Pos where{info.module, decl.chunk_index,
                    chunk.op.empty()
                        ? cir::VOID_REF
                        : static_cast<cir::Ref>(chunk.op.size() - 1)};
    error(DiagID::err_dependency_loop, where, info.qualified);
}

const air::Body* Analyzer::functionBody(std::uint32_t function,
                                        const Pos& from) {
    if (function >= function_decl.size() ||
        function >= out.functions.size() || function >= m_body_state.size()) {
        return nullptr;
    }
    const std::uint32_t index = function_decl[function];
    const std::thread::id me = std::this_thread::get_id();

    if (!m_parallel_bodies.load(std::memory_order_acquire)) {
        if (decls[index].sig != State::Done && !resolve(index, from)) {
            std::lock_guard<std::mutex> lock(m_body_mutex);
            if (m_body_state[function] == BodyStatus::Unbuilt) {
                m_body_state[function] = BodyStatus::Failed;
            }
            return nullptr;
        }
    } else if (decls[index].sig != State::Done) {
        // Every signature is resolved before the parallel body phase.
        {
            std::lock_guard<std::mutex> lock(m_body_mutex);
            if (m_body_state[function] == BodyStatus::Unbuilt) {
                m_body_state[function] = BodyStatus::Failed;
            }
        }
        return nullptr;
    }

    {
        std::unique_lock<std::mutex> lock(m_body_mutex);
        for (;;) {
            const BodyStatus state = m_body_state[function];
            if (state == BodyStatus::Done) {
                return &out.functions[function].body;
            }
            if (state == BodyStatus::Failed) {
                return nullptr;
            }
            if (state == BodyStatus::Building) {
                if (m_body_owner[function] == me) {
                    std::vector<std::uint32_t> cycle;
                    const auto start =
                        std::ranges::find(t_body_stack, function);
                    if (start != t_body_stack.end()) {
                        cycle.assign(start, t_body_stack.end());
                    } else {
                        cycle.push_back(function);
                    }
                    lock.unlock();
                    reportBodyCycle(from, std::move(cycle));
                    return nullptr;
                }
                const std::thread::id owner = m_body_owner[function];
                std::vector<std::uint32_t> cycle =
                    waitCycleLocked(me, owner, function);
                if (!cycle.empty()) {
                    lock.unlock();
                    reportBodyCycle(from, std::move(cycle));
                    return nullptr;
                }
                m_waiting_on[me] = function;
                m_body_cv.wait(lock, [&] {
                    const BodyStatus current = m_body_state[function];
                    return current == BodyStatus::Done ||
                           current == BodyStatus::Failed;
                });
                m_waiting_on.erase(me);
                continue;
            }
            m_body_state[function] = BodyStatus::Building;
            m_body_owner[function] = me;
            const std::uint32_t parent =
                t_body_stack.empty() ? air::c_no_id : t_body_stack.back();
            m_body_parent[function] = parent;
            m_body_child[function] = air::c_no_id;
            if (parent != air::c_no_id && parent < m_body_child.size()) {
                m_body_child[parent] = function;
            }
            try {
                t_body_stack.push_back(function);
            } catch (...) {
                if (parent != air::c_no_id && parent < m_body_child.size() &&
                    m_body_child[parent] == function) {
                    m_body_child[parent] = air::c_no_id;
                }
                m_body_state[function] = BodyStatus::Failed;
                m_body_owner[function] = {};
                m_body_cv.notify_all();
                throw;
            }
            break;
        }
    }

    const auto finish = [&](bool success) {
        {
            std::lock_guard<std::mutex> lock(m_body_mutex);
            const std::uint32_t parent = m_body_parent[function];
            if (parent != air::c_no_id && parent < m_body_child.size() &&
                m_body_child[parent] == function) {
                m_body_child[parent] = air::c_no_id;
            }
            m_body_child[function] = air::c_no_id;
            if (!t_body_stack.empty() && t_body_stack.back() == function) {
                t_body_stack.pop_back();
            }
            m_body_state[function] =
                success ? BodyStatus::Done : BodyStatus::Failed;
        }
        m_body_cv.notify_all();
    };

    bool ok = false;
    try {
        ok = buildFunction(index);
    } catch (...) {
        finish(false);
        throw;
    }
    finish(ok);
    return ok ? &out.functions[function].body : nullptr;
}

bool Analyzer::buildFunction(std::uint32_t decl) {
    const std::size_t errors = errorCount();
    const Ctx ctx = contextOf(decls[decl]);
    CheckedBody checked;

    TypeCheckPass type_check(*this);
    const bool type_ok = type_check.run(decl, ctx, checked);
    if (!checked.built) {
        return false;
    }

    ControlFlowPass control_flow(*this);
    control_flow.run(decl, ctx, checked);

    DefiniteInitializationPass definite_init(*this);
    definite_init.run(decl, ctx, checked);

    SemanticValidationPass validation(*this);
    validation.run(decl, ctx, checked);

    AirConstructionPass air(*this);
    air.run(decl, checked);

    return type_ok && !checked.poisoned && errorCount() == errors;
}

void Analyzer::buildBodies(core::WorkerPool* workers) {
    struct Pending {
        std::uint32_t function = 0;
        Pos where;
    };
    std::vector<Pending> pending;
    for (std::uint32_t function = 0; function < out.functions.size();
         ++function) {
        if (m_body_state[function] != BodyStatus::Unbuilt) {
            continue;
        }
        const std::uint32_t index = function_decl[function];
        const DeclInfo& info = decls[index];
        if (info.ignored || info.sig != State::Done) {
            continue;
        }
        const cir::Module& source = *modules[info.module].cir;
        const cir::Decl& decl = source.decls[info.index];
        if (decl.kind != cir::DeclKind::Function || decl.is_extern) {
            continue;
        }
        const cir::Chunk& chunk = source.chunks[decl.chunk_index];
        const cir::Ref fn = functionInst(chunk);
        if (fn == cir::VOID_REF ||
            cir::viewFunction(chunk, fn).body == cir::VOID_REF) {
            continue;
        }
        pending.push_back(Pending{
            function,
            Pos{info.module, decl.chunk_index,
                chunk.op.empty()
                    ? cir::VOID_REF
                    : static_cast<cir::Ref>(chunk.op.size() - 1)}});
    }
    if (pending.empty()) {
        return;
    }

    if (workers == nullptr || workers->worker_count() <= 1) {
        for (const Pending& item : pending) {
            if (m_body_state[item.function] == BodyStatus::Unbuilt) {
                (void)functionBody(item.function, item.where);
            }
        }
        return;
    }

    m_parallel_bodies.store(true, std::memory_order_release);
    auto mergeDiagnostics = [this](std::vector<Diagnostic>&& entries) {
        if (entries.empty()) {
            return;
        }
        std::lock_guard<std::mutex> lock(m_diag_mutex);
        diagnostics.insert(diagnostics.end(),
                           std::make_move_iterator(entries.begin()),
                           std::make_move_iterator(entries.end()));
    };
    try {
        for (const Pending& item : pending) {
            const std::uint32_t function = item.function;
            const Pos where = item.where;
            workers->submit([this, function, where, mergeDiagnostics] {
                TaskContext context;
                context.analyzer = this;
                TaskContext* previous = t_task_context;
                t_task_context = &context;
                struct ContextGuard {
                    TaskContext* previous;
                    ~ContextGuard() { t_task_context = previous; }
                } guard{previous};
                try {
                    (void)functionBody(function, where);
                } catch (...) {
                    mergeDiagnostics(std::move(context.diagnostics));
                    throw;
                }
                mergeDiagnostics(std::move(context.diagnostics));
            });
        }
    } catch (...) {
        // Tasks already submitted capture `this`; drain them before the
        // analyzer unwinds.
        try {
            workers->wait_idle();
        } catch (...) {
        }
        m_parallel_bodies.store(false, std::memory_order_release);
        throw;
    }
    try {
        workers->wait_idle();
    } catch (...) {
        m_parallel_bodies.store(false, std::memory_order_release);
        throw;
    }
    m_parallel_bodies.store(false, std::memory_order_release);
}

// -----------------------------------------------------------------------
// The program
// -----------------------------------------------------------------------
Result Analyzer::run(core::WorkerPool* workers) {
    decls.clear();
    function_decl.clear();
    diagnostics.clear();
    out = air::Module{};
    m_by_key.clear();
    m_imports.clear();
    m_struct_decl.clear();
    m_parallel_bodies.store(false, std::memory_order_release);
    comptime_depth = 0;

    DeclarationCollectionPass collection(*this);
    collection.run();

    // Function bodies may be built on demand while signatures and global
    // initializers are resolved at compile time, so the body coordination
    // tables must exist before the type-resolution pass starts.
    m_body_state.assign(out.functions.size(), BodyStatus::Unbuilt);
    m_body_owner.assign(out.functions.size(), std::thread::id{});
    m_body_parent.assign(out.functions.size(), air::c_no_id);
    m_body_child.assign(out.functions.size(), air::c_no_id);
    m_waiting_on.clear();

    ImportResolutionPass import_resolution(*this);
    import_resolution.run();

    NameResolutionPass name_resolution(*this);
    TypeResolutionPass type_resolution(*this);
    names_pass = &name_resolution;
    types_pass = &type_resolution;

    name_resolution.run();
    type_resolution.run();
    name_resolution.resolveStaticMembers();

    buildBodies(workers);

    names_pass = nullptr;
    types_pass = nullptr;

    std::ranges::stable_sort(diagnostics, [](const Diagnostic& a,
                                             const Diagnostic& b) {
        if (a.module != b.module) {
            return a.module < b.module;
        }
        if (a.offset != b.offset) {
            return a.offset < b.offset;
        }
        if (a.line != b.line) {
            return a.line < b.line;
        }
        if (a.column != b.column) {
            return a.column < b.column;
        }
        if (a.severity != b.severity) {
            return a.severity < b.severity;
        }
        if (a.id != b.id) {
            return a.id < b.id;
        }
        return a.message < b.message;
    });
    diagnostics.erase(
        std::unique(diagnostics.begin(), diagnostics.end(),
                    [](const Diagnostic& a, const Diagnostic& b) {
                        return a.id == b.id && a.module == b.module &&
                               a.offset == b.offset &&
                               a.message == b.message;
                    }),
        diagnostics.end());
    Result result;
    result.module = std::move(out);
    result.diagnostics = std::move(diagnostics);
    return result;
}

Result analyze(std::span<const SourceModule> modules, InternPool& pool,
               const Options& options, core::WorkerPool* workers) {
    Analyzer analyzer(modules, pool, options);
    return analyzer.run(workers);
}

}  // namespace cora::sema
