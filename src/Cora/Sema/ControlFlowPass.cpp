/**
 * @file ControlFlowPass.cpp
 * @brief Implements return-coverage and reachability analysis.
 */
#include "ControlFlowPass.h"

#include <algorithm>
#include <vector>

namespace cora::sema {

using diag::DiagID;

void ControlFlowPass::run(std::uint32_t decl, const Ctx& ctx,
                          CheckedBody& checked) {
    if (!checked.built) {
        return;
    }
    if (checked.unreachable_src != cir::VOID_REF) {
        m_a.report(DiagID::warn_unreachable_code,
                   ctx.at(checked.unreachable_src),
                   diag::format_diag(DiagID::warn_unreachable_code));
    }

    const air::Body& body = checked.body;
    if (body.blocks.empty() || decl >= m_a.decls.size()) {
        return;
    }

    const DeclInfo& info = m_a.decls[decl];
    if (info.type == 0) {
        return;
    }
    const TypeKey& signature = m_a.pool.type(info.type).key;
    if (signature.tag != TypeTag::Function) {
        return;
    }
    const TypeId result = signature.return_type;
    if (result == 0 ||
        m_a.pool.type(result).key.tag == TypeTag::Void) {
        return;
    }

    // Follow CFG edges from the entry to find the blocks that can execute.
    std::vector<char> reached(body.blocks.size(), 0);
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
        const air::Terminator& terminator = body.blocks[id].terminator;
        switch (terminator.kind) {
            case air::TerminatorKind::Goto:
                visit(terminator.a);
                break;
            case air::TerminatorKind::Switch:
                for (std::uint32_t index = 0; index < terminator.c; ++index) {
                    const std::size_t at = terminator.b + index;
                    if (at < body.cases.size()) {
                        visit(body.cases[at].target);
                    }
                }
                visit(terminator.d);
                break;
            case air::TerminatorKind::Call:
                if (terminator.a < body.calls.size()) {
                    visit(body.calls[terminator.a].next);
                }
                break;
            case air::TerminatorKind::Assert:
                visit(terminator.b);
                break;
            default:
                break;
        }
    }

    const auto isImplicitReturn = [&](cir::Ref source) {
        return std::ranges::find(checked.implicit_returns, source) !=
               checked.implicit_returns.end();
    };
    for (air::BlockId id = 0; id < body.blocks.size(); ++id) {
        if (reached[id] == 0) {
            continue;
        }
        const air::Terminator& terminator = body.blocks[id].terminator;
        if (terminator.kind != air::TerminatorKind::Return) {
            continue;
        }
        const cir::Ref source = id < body.terminator_src.size()
                                    ? body.terminator_src[id]
                                    : cir::VOID_REF;
        if (!isImplicitReturn(source)) {
            continue;
        }
        m_a.error(DiagID::err_missing_return, ctx.at(source),
                  m_a.name(result));
    }
}

}  // namespace cora::sema
