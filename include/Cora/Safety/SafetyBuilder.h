#pragma once

#include <Cora/AIR/Builder.h>
#include <Cora/Safety/SafetyInfo.h>

namespace cora::safety
{

    // ===========================================================================
    // SafetyBuilder — the bridge between AIR emission and borrow fact recording.
    //
    // It wraps AirBuilder; every method that produces a borrow-checking-relevant
    // instruction also populates the corresponding facts in SafetyInfo.
    // ===========================================================================
    class SafetyBuilder
    {
    public:
        SafetyBuilder(air::AirBuilder &air, SafetyInfo &info)
            : air_(air), info_(info) {}

        // ---- borrows --------------------------------------------------------
        air::InstRef borrow_shared(const Place &p, RegionId region, SrcLoc src = {});
        air::InstRef borrow_unique(const Place &p, RegionId region, SrcLoc src = {});

        // ---- memory ---------------------------------------------------------
        air::InstRef load(const Place &p, SrcLoc src = {});
        air::InstRef store(const Place &p, air::InstRef value, SrcLoc src = {});

        // ---- region liveness -----------------------------------------------
        // Emits a region_live instruction AND records region_live_at fact at
        // the current instruction index.
        air::InstRef mark_region_live(RegionId region, SrcLoc src = {});

        // ---- region constraints --------------------------------------------
        void require_outlives(RegionId a, RegionId b)
        {
            info_.facts.add_outlives(a, b);
        }

        // ---- helpers --------------------------------------------------------
        air::InstRef loan_marker(LoanId loan)
        {
            return air_.loan(loan);
        }

        SafetyInfo &info() noexcept { return info_; }
        const SafetyInfo &info() const noexcept { return info_; }

    private:
        air::AirBuilder &air_;
        SafetyInfo &info_;
    };

} // namespace cora::safety