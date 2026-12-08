#include <Cora/Safety/BorrowCheck.h>

namespace cora::safety
{

    BorrowCheckResult BorrowCheck::run(const air::Air &air)
    {
        result_ = {};
        result_.ok = true;

        // Phase 1: solve region constraints.
        solver_.solve();

        // Phase 2: compute per-block entry active-loan states.
        analyse_cfg(air);

        // Phase 3: walk each block, checking conflicts.
        for (uint32_t b = 0; b < air.blocks.size(); ++b)
        {
            State state = block_entry_states_[b];
            const auto &blk = air.blocks[b];
            for (uint32_t i = 0; i < blk.inst_count; ++i)
            {
                visit_instruction(air, blk.first_inst + i, state);
            }
        }

        result_.ok = result_.errors.empty();
        return result_;
    }

    void BorrowCheck::analyse_cfg(const air::Air &air)
    {
        const uint32_t n_loans = info_.loans.size();
        block_entry_states_.assign(air.blocks.size(), State{});

        for (auto &s : block_entry_states_)
        {
            s.active_loans.assign(n_loans, false);
        }
        if (air.blocks.empty())
            return;

        bool changed = true;
        while (changed)
        {
            changed = false;

            for (uint32_t b = 0; b < air.blocks.size(); ++b)
            {
                State state = block_entry_states_[b];
                const auto &blk = air.blocks[b];

                for (uint32_t i = 0; i < blk.inst_count; ++i)
                {
                    const uint32_t idx = blk.first_inst + i;
                    const auto tag = air.tags[idx];
                    if (tag == air::Inst::Tag::borrow_shared ||
                        tag == air::Inst::Tag::borrow_unique)
                    {
                        for (uint32_t lid = 0; lid < n_loans; ++lid)
                        {
                            if (info_.loans.at(lid).issued_at == idx)
                            {
                                state.active_loans[lid] = true;
                                break;
                            }
                        }
                    }
                }

                for (uint32_t succ : successors_of(air, b))
                {
                    for (uint32_t lid = 0; lid < n_loans; ++lid)
                    {
                        if (state.active_loans[lid] &&
                            !block_entry_states_[succ].active_loans[lid])
                        {
                            block_entry_states_[succ].active_loans[lid] = true;
                            changed = true;
                        }
                    }
                }
            }
        }
    }

    std::vector<uint32_t> BorrowCheck::successors_of(const air::Air &air,
                                                     uint32_t block_id) const
    {
        std::vector<uint32_t> succ;
        const auto &blk = air.blocks[block_id];
        switch (blk.term)
        {
        case air::TerminatorKind::Goto:
            if (blk.term_extra < air.extra.size())
            {
                succ.push_back(air.extra[blk.term_extra]);
            }
            break;
        case air::TerminatorKind::Branch:
            if (blk.term_extra + 2 < air.extra.size())
            {
                succ.push_back(air.extra[blk.term_extra + 1]);
                succ.push_back(air.extra[blk.term_extra + 2]);
            }
            break;
        case air::TerminatorKind::Switch:
        case air::TerminatorKind::Return:
        case air::TerminatorKind::Unreachable:
            break;
        }
        return succ;
    }

    bool BorrowCheck::loan_is_live(const Loan &loan, uint32_t inst_idx) const
    {
        // A loan is live at `inst_idx` iff its region is live at that point.
        return info_.facts.is_region_live_at(loan.region, inst_idx);
    }

    void BorrowCheck::visit_instruction(const air::Air &air, uint32_t inst_idx,
                                        State &state)
    {
        const auto tag = air.tags[inst_idx];

        // Kill loans whose region is no longer live at this point.
        for (uint32_t lid = 0; lid < info_.loans.size(); ++lid)
        {
            if (!state.active_loans[lid])
                continue;
            if (!loan_is_live(info_.loans.at(lid), inst_idx))
            {
                state.active_loans[lid] = false;
            }
        }

        // On a store, check for conflicts against still-active loans.
        if (tag == air::Inst::Tag::store)
        {
            StoreOperands sop = decode_store(air, inst_idx);
            for (uint32_t lid = 0; lid < info_.loans.size(); ++lid)
            {
                if (!state.active_loans[lid])
                    continue;
                const Loan &loan = info_.loans.at(lid);
                if (sop.place.may_overlap_with(loan.place))
                {
                    report_conflict(air, inst_idx, lid);
                }
            }
        }
    }

    void BorrowCheck::report_conflict(const air::Air & /*air*/, uint32_t inst_idx,
                                      LoanId lid)
    {
        BorrowError err;
        const Loan &loan = info_.loans.at(lid);
        if (loan.mutability == Mutability::Shared)
        {
            err.message = "cannot mutate a place that is immutably borrowed";
        }
        else
        {
            err.message = "cannot mutate a place that is mutably borrowed";
        }

        err.primary = info_.src_of(inst_idx);
        err.loan_issued = info_.src_of(loan.issued_at);

        // Record the invalidation fact for completeness (consumed by future passes).
        info_.facts.add_loan_invalidated(lid, inst_idx);

        result_.errors.push_back(std::move(err));
    }

} // namespace cora::safety