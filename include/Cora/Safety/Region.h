#pragma once

#include <cstdint>
#include <unordered_map>
#include <vector>

namespace cora::safety
{

    // ===========================================================================
    // Regions — abstract lifetimes.
    // ===========================================================================

    enum class RegionKind : uint8_t
    {
        Static,      // 'static
        Universal,   // named lifetime parameter
        Existential, // inferred region variable
        Placeholder, // higher-ranked placeholder
    };

    struct Region
    {
        RegionKind kind = RegionKind::Existential;
        uint32_t index = 0;
    };

    using RegionId = uint32_t;

    // Well-known region IDs assigned during construction.
    constexpr RegionId kStaticRegionId = 0;
    constexpr RegionId kEmptyRegionId = 1;

    class RegionInterner
    {
    public:
        RegionInterner();

        RegionId intern(Region r);
        const Region &at(RegionId id) const { return regions_.at(id); }

        uint32_t size() const noexcept { return static_cast<uint32_t>(regions_.size()); }
        const std::vector<Region> &all() const noexcept { return regions_; }
        std::vector<Region> &all_mut() noexcept { return regions_; }

        RegionId static_region() const noexcept { return kStaticRegionId; }
        RegionId empty_region() const noexcept { return kEmptyRegionId; }

        void clear();

    private:
        std::vector<Region> regions_;
        std::unordered_map<uint64_t, RegionId> table_;
    };

} // namespace cora::safety