#include <Cora/Safety/SafetyBuilder.h>

namespace cora::safety
{

    static void record_src(SafetyInfo &info, uint32_t inst_idx, const SrcLoc &src)
    {
        if (src.valid())
            info.inst_src_locs[inst_idx] = src;
    }

    air::InstRef SafetyBuilder::borrow_shared(const Place &p, RegionId region, SrcLoc src)
    {
        const uint32_t place_start = encode_place(air_.air(), p);
        const uint32_t proj_len = static_cast<uint32_t>(p.projections.size());

        air::InstRef ref = air_.borrow_shared(place_start, proj_len, region);

        Loan loan;
        loan.place = p;
        loan.mutability = Mutability::Shared;
        loan.region = region;
        loan.issued_at = ref.index;

        const LoanId lid = info_.loans.issue(loan);
        info_.facts.add_loan_issued(lid, ref.index);
        info_.facts.borrow_region[lid] = region;
        record_src(info_, ref.index, src);
        return ref;
    }

    air::InstRef SafetyBuilder::borrow_unique(const Place &p, RegionId region, SrcLoc src)
    {
        const uint32_t place_start = encode_place(air_.air(), p);
        const uint32_t proj_len = static_cast<uint32_t>(p.projections.size());

        air::InstRef ref = air_.borrow_unique(place_start, proj_len, region);

        Loan loan;
        loan.place = p;
        loan.mutability = Mutability::Unique;
        loan.region = region;
        loan.issued_at = ref.index;

        const LoanId lid = info_.loans.issue(loan);
        info_.facts.add_loan_issued(lid, ref.index);
        info_.facts.borrow_region[lid] = region;
        record_src(info_, ref.index, src);
        return ref;
    }

    air::InstRef SafetyBuilder::load(const Place &p, SrcLoc src)
    {
        const uint32_t place_start = encode_place(air_.air(), p);
        const uint32_t proj_len = static_cast<uint32_t>(p.projections.size());
        air::InstRef ref = air_.load(place_start, proj_len);
        record_src(info_, ref.index, src);
        return ref;
    }

    air::InstRef SafetyBuilder::store(const Place &p, air::InstRef value, SrcLoc src)
    {
        const uint32_t place_start = encode_place(air_.air(), p);
        const uint32_t proj_len = static_cast<uint32_t>(p.projections.size());
        air::InstRef ref = air_.store(place_start, proj_len, value);
        record_src(info_, ref.index, src);
        return ref;
    }

    air::InstRef SafetyBuilder::mark_region_live(RegionId region, SrcLoc src)
    {
        air::InstRef ref = air_.region_live(region);
        info_.facts.add_region_live(region, ref.index);
        record_src(info_, ref.index, src);
        return ref;
    }

} // namespace cora::safety