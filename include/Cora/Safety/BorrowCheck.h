#pragma once

#include <Cora/AIR/AIR.h>
#include <Cora/Safety/RegionSolve.h>
#include <Cora/Safety/SafetyInfo.h>

#include <optional>
#include <string>
#include <vector>

namespace cora::safety
{

    // ===========================================================================
    // Diagnostics
    // ===========================================================================
    struct BorrowError
    {
        std::string message;
        std::optional<SrcLoc> primary;     // where the conflict occurs
        std::optional<SrcLoc> loan_issued; // where the conflicting loan was created
    };

    struct BorrowCheckResult
    {
        bool ok = true;
        std::vector<BorrowError> errors;
    };

    // ===========================================================================
    // BorrowCheck — flow-sensitive dataflow over the AIR CFG.
    //
    // Two-phase analysis:
    //   1. RegionSolve computes the outlives closure.
    //   2. Forward dataflow computes the set of active loans at each block entry.
    //   3. A per-instruction pass reports conflicts between stores and active loans.
    // ===========================================================================
    class BorrowCheck
    {
    public:
        explicit BorrowCheck(SafetyInfo &info) : info_(info) {}

        BorrowCheckResult run(const air::Air &air);

    private:
        struct State
        {
            std::vector<bool> active_loans; // indexed by LoanId
        };

        void analyse_cfg(const air::Air &air);
        std::vector<uint32_t> successors_of(const air::Air &air, uint32_t block_id) const;
        void visit_instruction(const air::Air &air, uint32_t inst_idx, State &state);
        bool loan_is_live(const Loan &loan, uint32_t inst_idx) const;
        void report_conflict(const air::Air &air, uint32_t inst_idx, LoanId lid);

        SafetyInfo &info_;
        RegionSolve solver_{info_};
        std::vector<State> block_entry_states_;
        BorrowCheckResult result_;
    };

} // namespace cora::safety