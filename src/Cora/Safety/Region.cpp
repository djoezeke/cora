#include <Cora/Safety/Region.h>

namespace cora::safety
{

    RegionInterner::RegionInterner() { clear(); }

    void RegionInterner::clear()
    {
        regions_.clear();
        table_.clear();
        // Reserve the two well-known regions at fixed IDs.
        regions_.push_back({RegionKind::Static, 0});      // kStaticRegionId
        regions_.push_back({RegionKind::Existential, 0}); // kEmptyRegionId
        table_[(static_cast<uint64_t>(RegionKind::Static) << 32) | 0] = kStaticRegionId;
        table_[(static_cast<uint64_t>(RegionKind::Existential) << 32) | 0] = kEmptyRegionId;
    }

    RegionId RegionInterner::intern(Region r)
    {
        const uint64_t key = (static_cast<uint64_t>(r.kind) << 32) | r.index;
        auto it = table_.find(key);
        if (it != table_.end())
            return it->second;

        RegionId id = static_cast<RegionId>(regions_.size());
        regions_.push_back(r);
        table_[key] = id;
        return id;
    }

} // namespace cora::safety