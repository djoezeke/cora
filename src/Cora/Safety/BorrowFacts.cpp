#include <Cora/Safety/BorrowFacts.h>

#include <algorithm>

namespace cora::safety
{

    bool BorrowFacts::is_region_live_at(RegionId region, uint32_t point) const
    {
        auto it = region_live_at.find(region);
        if (it == region_live_at.end())
            return false;
        return std::find(it->second.begin(), it->second.end(), point) != it->second.end();
    }

    void BorrowFacts::clear()
    {
        loan_issued_at.clear();
        loan_invalidated_at.clear();
        region_live_at.clear();
        outlives.clear();
        borrow_region.clear();
    }

} // namespace cora::safety