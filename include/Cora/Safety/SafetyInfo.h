#pragma once

#include <Cora/Safety/BorrowFacts.h>
#include <Cora/Safety/Loan.h>
#include <Cora/Safety/Place.h>
#include <Cora/Safety/Region.h>

#include <cstdint>
#include <unordered_map>

namespace cora::safety
{

    // ===========================================================================
    // AIR ↔ Safety encoding contracts
    // ===========================================================================
    // AIR is a *pure representation*; the following opaque-u32 conventions give
    // these indices meaning inside Safety.
    //
    //   borrow_shared / borrow_unique:
    //     data = start (index into Air::extra)
    //     extra[start + 0] = place_start  (offset of a place encoding in extra)
    //     extra[start + 1] = place_len    (number of projections)
    //     extra[start + 2] = region       (RegionId)
    //
    //   Place encoding (at extra[place_start]):
    //     extra[place_start + 0]         = local
    //     extra[place_start + 1 + 2*i]   = projection[i].kind
    //     extra[place_start + 2 + 2*i]   = projection[i].payload
    //
    //   store:
    //     data = start
    //     extra[start + 0] = place_start
    //     extra[start + 1] = place_len
    //     extra[start + 2] = value_inst (InstRef::index)
    //
    //   load:
    //     data = pack32(place_start, place_len)  // hi = start, lo = len
    //
    //   loan:        data = LoanId
    //   region_live: data = RegionId
    // ===========================================================================

    // Source location attached to an instruction for diagnostics.
    struct SrcLoc
    {
        uint32_t file_id = 0;
        uint32_t byte_offset = 0;
        bool valid() const noexcept { return file_id != 0; }
    };

    struct SafetyInfo
    {
        RegionInterner regions;
        LoanTable loans;
        BorrowFacts facts;

        // Per-instruction source locations (populated by SafetyBuilder).
        std::unordered_map<uint32_t, SrcLoc> inst_src_locs;

        // Query helper.
        std::optional<SrcLoc> src_of(uint32_t inst_idx) const
        {
            auto it = inst_src_locs.find(inst_idx);
            if (it == inst_src_locs.end())
                return std::nullopt;
            return it->second;
        }

        void clear();
    };

} // namespace cora::safety