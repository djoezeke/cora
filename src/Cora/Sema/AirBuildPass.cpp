/**
 * @file AirBuildPass.cpp
 * @brief Implements pruning of reachable blocks and AIR installation.
 */
#include "AirBuildPass.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

namespace cora::sema {

air::Body AirConstructionPass::finalizeBody(air::Body raw) {
    if (raw.blocks.empty()) {
        return raw;
    }

    // Mark blocks reachable from the entry.
    std::vector<char> reached(raw.blocks.size(), 0);
    std::vector<air::BlockId> pending{0};
    reached[0] = 1;
    const auto visit = [&](air::BlockId target) {
        if (target < reached.size() && reached[target] == 0) {
            reached[target] = 1;
            pending.push_back(target);
        }
    };
    while (!pending.empty()) {
        const air::BlockId id = pending.back();
        pending.pop_back();
        const air::Terminator& terminator = raw.blocks[id].terminator;
        switch (terminator.kind) {
            case air::TerminatorKind::Goto:
                visit(terminator.a);
                break;
            case air::TerminatorKind::Switch:
                for (std::uint32_t index = 0; index < terminator.c; ++index) {
                    const std::size_t at = terminator.b + index;
                    if (at < raw.cases.size()) {
                        visit(raw.cases[at].target);
                    }
                }
                visit(terminator.d);
                break;
            case air::TerminatorKind::Call:
                if (terminator.a < raw.calls.size()) {
                    visit(raw.calls[terminator.a].next);
                }
                break;
            case air::TerminatorKind::Assert:
                visit(terminator.b);
                break;
            default:
                break;
        }
    }

    std::vector<air::BlockId> renumber(raw.blocks.size(), air::c_no_id);
    air::BlockId count = 0;
    for (air::BlockId id = 0; id < raw.blocks.size(); ++id) {
        if (reached[id] != 0) {
            renumber[id] = count++;
        }
    }
    const auto remap = [&](std::uint32_t& target) {
        if (target < renumber.size() && renumber[target] != air::c_no_id) {
            target = renumber[target];
        }
    };

    air::Body out;
    out.arg_count = raw.arg_count;
    out.locals = std::move(raw.locals);
    out.places = std::move(raw.places);
    out.projections = std::move(raw.projections);
    out.rvalues = std::move(raw.rvalues);
    out.operands = std::move(raw.operands);
    out.constants = std::move(raw.constants);
    out.calls = std::move(raw.calls);
    out.cases = std::move(raw.cases);
    out.local_src = std::move(raw.local_src);
    out.blocks.reserve(count);
    out.terminator_src.reserve(count);
    out.statements.reserve(raw.statements.size());
    out.statement_src.reserve(raw.statement_src.size());

    for (air::BlockId id = 0; id < raw.blocks.size(); ++id) {
        if (reached[id] == 0) {
            continue;
        }
        const air::BasicBlock& block = raw.blocks[id];
        air::BasicBlock result;
        result.statements.start =
            static_cast<std::uint32_t>(out.statements.size());
        const std::size_t begin = block.statements.start;
        const std::size_t end = begin + block.statements.count;
        const std::size_t limit = std::min(end, raw.statements.size());
        for (std::size_t index = begin; index < limit; ++index) {
            out.statements.push_back(raw.statements[index]);
            out.statement_src.push_back(
                index < raw.statement_src.size() ? raw.statement_src[index]
                                                 : cir::VOID_REF);
        }
        result.statements.count = static_cast<std::uint32_t>(
            out.statements.size() - result.statements.start);

        air::Terminator terminator = block.terminator;
        switch (terminator.kind) {
            case air::TerminatorKind::Goto:
                remap(terminator.a);
                break;
            case air::TerminatorKind::Switch:
                for (std::uint32_t index = 0; index < terminator.c; ++index) {
                    const std::size_t at = terminator.b + index;
                    if (at < out.cases.size()) {
                        remap(out.cases[at].target);
                    }
                }
                remap(terminator.d);
                break;
            case air::TerminatorKind::Call:
                if (terminator.a < out.calls.size()) {
                    remap(out.calls[terminator.a].next);
                }
                break;
            case air::TerminatorKind::Assert:
                remap(terminator.b);
                break;
            default:
                break;
        }
        result.terminator = terminator;
        out.blocks.push_back(result);
        out.terminator_src.push_back(
            id < raw.terminator_src.size() ? raw.terminator_src[id]
                                           : cir::VOID_REF);
    }
    return out;
}

void AirConstructionPass::run(std::uint32_t decl, CheckedBody& checked) {
    if (!checked.built || decl >= m_a.decls.size()) {
        return;
    }
    const DeclInfo& info = m_a.decls[decl];
    if (info.air == air::c_no_id || info.air >= m_a.out.functions.size()) {
        return;
    }
    m_a.out.functions[info.air].body =
        finalizeBody(std::move(checked.body));
    checked.body = air::Body{};
}

}  // namespace cora::sema
