#pragma once

#include <Cora/Safety/Loan.h>
#include <Cora/Safety/Region.h>

#include <cstdint>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace cora::safety
{

    // ===========================================================================
    // Borrow-checking facts.
    //
    // These are the fact tables consumed by the Polonius-style dataflow analysis.
    // All keys use absolute instruction indices (InstRef::index).
    // ===========================================================================
    struct BorrowFacts
    {
        // loan_issued_at(loan, point)
        std::unordered_map<LoanId, uint32_t> loan_issued_at;

        // loan_invalidated_at(loan, point)
        std::unordered_map<LoanId, std::vector<uint32_t>> loan_invalidated_at;

        // region_live_at(region, point)
        std::unordered_map<RegionId, std::vector<uint32_t>> region_live_at;

        // outlives(a, b) — region a must outlive region b
        std::unordered_set<uint64_t> outlives;

        // borrow_region(loan, region)
        std::unordered_map<LoanId, RegionId> borrow_region;

        // ---- helpers ---------------------------------------------------------
        void add_loan_issued(LoanId loan, uint32_t point)
        {
            loan_issued_at[loan] = point;
        }
        void add_loan_invalidated(LoanId loan, uint32_t point)
        {
            loan_invalidated_at[loan].push_back(point);
        }
        void add_region_live(RegionId region, uint32_t point)
        {
            region_live_at[region].push_back(point);
        }
        void add_outlives(RegionId a, RegionId b)
        {
            outlives.insert((static_cast<uint64_t>(a) << 32) | b);
        }

        // Query whether a given region is explicitly marked live at a point.
        bool is_region_live_at(RegionId region, uint32_t point) const;

        // Query whether `a` outlives `b` (transitive closure NOT included here;
        // use RegionSolve::outlives for the transitive version).
        bool has_outlives(RegionId a, RegionId b) const
        {
            return outlives.count((static_cast<uint64_t>(a) << 32) | b) != 0;
        }

        void clear();
    };

} // namespace cora::safety