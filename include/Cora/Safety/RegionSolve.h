#pragma once

#include <Cora/Safety/SafetyInfo.h>

#include <cstdint>
#include <unordered_set>

namespace cora::safety
{

    // ===========================================================================
    // RegionSolve — Polonius-style outlives constraint solver.
    //
    // Computes the transitive closure of `outlives` facts and exposes it for
    // query by the borrow checker.
    // ===========================================================================
    class RegionSolve
    {
    public:
        explicit RegionSolve(SafetyInfo &info) : info_(info) {}

        // Compute the outlives closure. Returns true if the constraint set is
        // internally consistent (no cycles that would break Polonius's model —
        // cycles are currently tolerated and merged into SCCs, always returning
        // true; a future refinement will reject impossible cycles).
        bool solve();

        // Query the transitive outlives relation (only valid after solve()).
        bool outlives(RegionId a, RegionId b) const;

        // Reset solver state (does not modify SafetyInfo).
        void reset();

    private:
        SafetyInfo &info_;
        std::unordered_set<uint64_t> closure_;
        bool solved_ = false;
    };

} // namespace cora::safety