/**
 * @file DefiniteInitPass.cpp
 * @brief Implements forward must-initialization dataflow over a checked CFG.
 */
#include "DefiniteInitPass.h"

#include <algorithm>
#include <cstdint>
#include <deque>
#include <string>
#include <vector>

namespace cora::sema {

using diag::DiagID;

namespace {

using Path = std::vector<std::uint32_t>;

constexpr std::uint32_t c_field_token = 1U << 30U;
constexpr std::uint32_t c_index_token = 2U << 30U;
constexpr std::uint32_t c_deref_token = 3U << 30U;
constexpr std::uint32_t c_token_arg_mask = (1U << 30U) - 1U;

/// @brief Per-local facts, each an antichain of definitely initialized paths.
struct InitState {
    std::vector<std::vector<Path>> paths;
};

[[nodiscard]] bool isPrefix(const Path& prefix, const Path& path) {
    return prefix.size() <= path.size() &&
           std::equal(prefix.begin(), prefix.end(), path.begin());
}

[[nodiscard]] bool coveredBy(const std::vector<Path>& paths,
                             const Path& required) {
    return std::ranges::any_of(
        paths, [&](const Path& path) { return isPrefix(path, required); });
}

/// @brief Sorts paths and removes duplicates and implied descendants.
void normalize(std::vector<Path>& paths) {
    std::ranges::sort(paths);
    paths.erase(std::unique(paths.begin(), paths.end()), paths.end());
    std::vector<Path> kept;
    kept.reserve(paths.size());
    for (const Path& path : paths) {
        if (kept.empty() || !isPrefix(kept.back(), path)) {
            kept.push_back(path);
        }
    }
    paths = std::move(kept);
}

[[nodiscard]] bool sameState(const InitState& a, const InitState& b) {
    return a.paths == b.paths;
}

[[nodiscard]] InitState intersectStates(const InitState& a,
                                        const InitState& b) {
    InitState result;
    result.paths.resize(a.paths.size());
    for (std::size_t local = 0; local < a.paths.size(); ++local) {
        std::vector<Path> paths;
        for (const Path& path : a.paths[local]) {
            if (coveredBy(b.paths[local], path)) {
                paths.push_back(path);
            }
        }
        for (const Path& path : b.paths[local]) {
            if (coveredBy(a.paths[local], path)) {
                paths.push_back(path);
            }
        }
        normalize(paths);
        result.paths[local] = std::move(paths);
    }
    return result;
}

/// @brief Returns the successors of block `id` in deterministic order.
[[nodiscard]] std::vector<air::BlockId> successorsOf(const air::Body& body,
                                                     air::BlockId id) {
    std::vector<air::BlockId> result;
    if (id >= body.blocks.size()) {
        return result;
    }
    const air::Terminator& terminator = body.blocks[id].terminator;
    const auto add = [&](air::BlockId target) {
        if (target < body.blocks.size() &&
            std::ranges::find(result, target) == result.end()) {
            result.push_back(target);
        }
    };
    switch (terminator.kind) {
        case air::TerminatorKind::Goto:
            add(terminator.a);
            break;
        case air::TerminatorKind::Switch:
            for (std::uint32_t index = 0; index < terminator.c; ++index) {
                const std::size_t at = terminator.b + index;
                if (at < body.cases.size()) {
                    add(body.cases[at].target);
                }
            }
            add(terminator.d);
            break;
        case air::TerminatorKind::Call:
            if (terminator.a < body.calls.size()) {
                add(body.calls[terminator.a].next);
            }
            break;
        case air::TerminatorKind::Assert:
            add(terminator.b);
            break;
        default:
            break;
    }
    return result;
}

/// @brief Solves must-initialization and optionally reports reads.
class InitSolver {
   public:
    InitSolver(Analyzer& analyzer, const Ctx& ctx, const air::Body& body)
        : m_a(analyzer), m_ctx(ctx), m_body(body) {}

    void run() {
        if (m_body.blocks.empty() || m_body.locals.empty()) {
            return;
        }
        m_reached = computeReachable();
        const InitState initial = initialState();
        std::vector<InitState> entry(m_body.blocks.size(), topState());
        entry[0] = initial;

        std::deque<air::BlockId> work;
        std::vector<char> queued(m_body.blocks.size(), 0);
        work.push_back(0);
        queued[0] = 1;
        while (!work.empty()) {
            const air::BlockId id = work.front();
            work.pop_front();
            queued[id] = 0;
            if (m_reached[id] == 0) {
                continue;
            }
            const InitState out = transfer(entry[id], id, false);
            for (const air::BlockId successor : successorsOf(m_body, id)) {
                if (m_reached[successor] == 0) {
                    continue;
                }
                InitState merged = intersectStates(entry[successor], out);
                if (!sameState(merged, entry[successor])) {
                    entry[successor] = std::move(merged);
                    if (queued[successor] == 0) {
                        queued[successor] = 1;
                        work.push_back(successor);
                    }
                }
            }
        }

        for (air::BlockId id = 0; id < m_body.blocks.size(); ++id) {
            if (m_reached[id] != 0) {
                (void)transfer(entry[id], id, true);
            }
        }
    }

   private:
    [[nodiscard]] std::vector<char> computeReachable() const {
        std::vector<char> reached(m_body.blocks.size(), 0);
        std::vector<air::BlockId> pending{0};
        reached[0] = 1;
        while (!pending.empty()) {
            const air::BlockId id = pending.back();
            pending.pop_back();
            for (const air::BlockId successor : successorsOf(m_body, id)) {
                if (reached[successor] == 0) {
                    reached[successor] = 1;
                    pending.push_back(successor);
                }
            }
        }
        return reached;
    }

    [[nodiscard]] InitState initialState() const {
        InitState state;
        state.paths.resize(m_body.locals.size());
        for (std::size_t local = 0; local < m_body.locals.size(); ++local) {
            if (m_body.locals[local].kind != air::LocalKind::User) {
                state.paths[local].push_back(Path{});
            }
        }
        return state;
    }

    [[nodiscard]] InitState topState() const {
        InitState state;
        state.paths.resize(m_body.locals.size());
        for (std::vector<Path>& paths : state.paths) {
            paths.push_back(Path{});
        }
        return state;
    }

    [[nodiscard]] Path buildPath(const air::Place& place, bool& hasDeref,
                                 std::size_t& firstDeref) const {
        Path path;
        hasDeref = false;
        firstDeref = 0;
        const std::size_t begin = place.path.start;
        const std::size_t end = begin + place.path.count;
        if (end > m_body.projections.size()) {
            return path;
        }
        for (std::size_t index = begin; index < end; ++index) {
            const air::Projection& step = m_body.projections[index];
            switch (step.kind) {
                case air::ProjectionKind::Field:
                    path.push_back(c_field_token |
                                   (step.arg & c_token_arg_mask));
                    break;
                case air::ProjectionKind::Index:
                    path.push_back(c_index_token);
                    break;
                case air::ProjectionKind::Deref:
                    if (!hasDeref) {
                        hasDeref = true;
                        firstDeref = path.size();
                    }
                    path.push_back(c_deref_token);
                    break;
            }
        }
        return path;
    }

    [[nodiscard]] bool isInitialized(const InitState& state,
                                     air::LocalId local,
                                     const Path& required) const {
        if (local >= state.paths.size()) {
            return true;
        }
        return coveredBy(state.paths[local], required);
    }

    void reportUninitialized(cir::Ref source, air::LocalId local) {
        if (source == cir::VOID_REF) {
            return;
        }
        const std::string_view stored =
            m_body.locals[local].name != 0
                ? m_a.pool.string_or_empty(m_body.locals[local].name)
                : std::string_view{};
        const std::string name =
            stored.empty() ? std::string("$local") : std::string(stored);
        m_a.error(DiagID::err_maybe_uninitialized, m_ctx.at(source), name);
    }

    void checkPlace(const InitState& state, air::PlaceId place_id,
                    cir::Ref source, bool report) {
        if (place_id >= m_body.places.size()) {
            return;
        }
        const air::Place& place = m_body.places[place_id];
        if (place.local >= m_body.locals.size() ||
            m_body.locals[place.local].kind != air::LocalKind::User) {
            return;
        }
        bool hasDeref = false;
        std::size_t firstDeref = 0;
        Path path = buildPath(place, hasDeref, firstDeref);
        Path required = path;
        if (hasDeref) {
            required.assign(path.begin(), path.begin() + firstDeref);
        }
        if (!isInitialized(state, place.local, required) && report) {
            reportUninitialized(source, place.local);
        }
    }

    void checkOperand(const InitState& state, std::uint32_t bits,
                      cir::Ref source, bool report) {
        const air::Operand operand{bits};
        if (operand.kind() == air::OperandKind::Const) {
            return;
        }
        checkPlace(state, operand.id(), source, report);
    }

    void checkRvalue(const InitState& state, const air::Rvalue& rvalue,
                     cir::Ref source, bool report) {
        switch (rvalue.kind) {
            case air::RvalueKind::Use:
                checkOperand(state, rvalue.a, source, report);
                break;
            case air::RvalueKind::Ref:
            case air::RvalueKind::RawRef:
            case air::RvalueKind::Len:
                checkPlace(state, rvalue.a, source, report);
                break;
            case air::RvalueKind::Unary:
                checkOperand(state, rvalue.a, source, report);
                break;
            case air::RvalueKind::Binary:
                checkOperand(state, rvalue.a, source, report);
                checkOperand(state, rvalue.b, source, report);
                break;
            case air::RvalueKind::Cast:
                checkOperand(state, rvalue.a, source, report);
                break;
            case air::RvalueKind::Aggregate:
                for (std::uint32_t index = 0; index < rvalue.c; ++index) {
                    const std::size_t at =
                        static_cast<std::size_t>(rvalue.a) + index;
                    if (at < m_body.operands.size()) {
                        checkOperand(state, m_body.operands[at].bits, source,
                                     report);
                    }
                }
                break;
            case air::RvalueKind::Slice:
                checkPlace(state, rvalue.a, source, report);
                checkOperand(state, rvalue.b, source, report);
                checkOperand(state, rvalue.c, source, report);
                break;
        }
    }

    void promoteIfComplete(InitState& state, air::LocalId local,
                           TypeId type) const {
        if (type == 0) {
            return;
        }
        const TypeKey& key = m_a.pool.type(type).key;
        if (key.tag != TypeTag::Struct) {
            return;
        }
        const auto& fields = m_a.pool.fields(type);
        for (std::size_t index = 0; index < fields.size(); ++index) {
            Path field_path{c_field_token |
                            (static_cast<std::uint32_t>(index) &
                             c_token_arg_mask)};
            if (!coveredBy(state.paths[local], field_path)) {
                return;
            }
        }
        state.paths[local].clear();
        state.paths[local].push_back(Path{});
    }

    void markPath(InitState& state, air::LocalId local, Path path,
                  TypeId type) const {
        if (local >= state.paths.size()) {
            return;
        }
        if (path.empty()) {
            state.paths[local].clear();
            state.paths[local].push_back(Path{});
            return;
        }
        if (coveredBy(state.paths[local], path)) {
            return;
        }
        std::vector<Path>& paths = state.paths[local];
        std::erase_if(paths, [&](const Path& existing) {
            return isPrefix(path, existing);
        });
        paths.push_back(std::move(path));
        normalize(paths);
        promoteIfComplete(state, local, type);
    }

    void writePlace(InitState& state, air::PlaceId place_id, cir::Ref source,
                    bool report) {
        if (place_id >= m_body.places.size()) {
            return;
        }
        const air::Place& place = m_body.places[place_id];
        if (place.local >= m_body.locals.size() ||
            m_body.locals[place.local].kind != air::LocalKind::User) {
            return;
        }
        bool hasDeref = false;
        std::size_t firstDeref = 0;
        Path path = buildPath(place, hasDeref, firstDeref);
        if (hasDeref) {
            Path required(path.begin(), path.begin() + firstDeref);
            if (!isInitialized(state, place.local, required) && report) {
                reportUninitialized(source, place.local);
            }
            return;
        }
        markPath(state, place.local, std::move(path),
                 m_body.locals[place.local].type);
    }

    [[nodiscard]] InitState transfer(InitState state, air::BlockId block,
                                     bool report) {
        InitSolver& self = *this;
        if (block >= m_body.blocks.size()) {
            return state;
        }
        const air::BasicBlock& basic = m_body.blocks[block];
        const std::size_t begin = basic.statements.start;
        const std::size_t end = begin + basic.statements.count;
        if (end > m_body.statements.size()) {
            return state;
        }
        for (std::size_t index = begin; index < end; ++index) {
            const air::Statement& statement = m_body.statements[index];
            const cir::Ref source = index < m_body.statement_src.size()
                                        ? m_body.statement_src[index]
                                        : cir::VOID_REF;
            if (statement.kind != air::StatementKind::Assign) {
                continue;
            }
            if (statement.a < m_body.places.size() &&
                statement.b < m_body.rvalues.size()) {
                self.checkRvalue(state, m_body.rvalues[statement.b], source,
                                 report);
                self.writePlace(state, statement.a, source, report);
            }
        }

        const air::Terminator& terminator = basic.terminator;
        const cir::Ref source = block < m_body.terminator_src.size()
                                    ? m_body.terminator_src[block]
                                    : cir::VOID_REF;
        switch (terminator.kind) {
            case air::TerminatorKind::Switch:
                self.checkOperand(state, terminator.a, source, report);
                break;
            case air::TerminatorKind::Assert:
                self.checkOperand(state, terminator.a, source, report);
                break;
            case air::TerminatorKind::Call:
                if (terminator.a < m_body.calls.size()) {
                    const air::Call& call = m_body.calls[terminator.a];
                    if (call.kind == air::CalleeKind::Indirect) {
                        self.checkOperand(state, call.callee, source, report);
                    }
                    const std::size_t args_end =
                        static_cast<std::size_t>(call.args.start) +
                        call.args.count;
                    if (args_end <= m_body.operands.size()) {
                        for (std::uint32_t index = 0; index < call.args.count;
                             ++index) {
                            self.checkOperand(
                                state,
                                m_body.operands[call.args.start + index].bits,
                                source, report);
                        }
                    }
                    self.writePlace(state, call.result, source, false);
                }
                break;
            default:
                break;
        }
        return state;
    }

    Analyzer& m_a;
    const Ctx& m_ctx;
    const air::Body& m_body;
    std::vector<char> m_reached;
};

}  // namespace

void DefiniteInitializationPass::run(std::uint32_t /*decl*/, const Ctx& ctx,
                                     CheckedBody& checked) {
    if (!checked.built || checked.body.blocks.empty() ||
        checked.body.locals.empty()) {
        return;
    }
    InitSolver solver(m_a, ctx, checked.body);
    solver.run();
}

}  // namespace cora::sema
