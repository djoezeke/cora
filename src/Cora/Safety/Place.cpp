#include <Cora/Safety/Place.h>

#include <algorithm>

namespace cora::safety
{

    bool Place::is_prefix_of(const Place &other) const noexcept
    {
        if (local != other.local)
            return false;
        if (projections.size() > other.projections.size())
            return false;
        for (size_t i = 0; i < projections.size(); ++i)
        {
            if (projections[i].kind != other.projections[i].kind ||
                projections[i].payload != other.projections[i].payload)
            {
                return false;
            }
        }
        return true;
    }

    bool Place::equals(const Place &other) const noexcept
    {
        if (local != other.local)
            return false;
        if (projections.size() != other.projections.size())
            return false;
        for (size_t i = 0; i < projections.size(); ++i)
        {
            if (projections[i].kind != other.projections[i].kind ||
                projections[i].payload != other.projections[i].payload)
            {
                return false;
            }
        }
        return true;
    }

    bool Place::may_overlap_with(const Place &other) const noexcept
    {
        if (local != other.local)
            return false;

        const size_t n = std::min(projections.size(), other.projections.size());
        for (size_t i = 0; i < n; ++i)
        {
            if (projections[i].kind != other.projections[i].kind)
                return false;
            if (projections[i].kind == ProjectionKind::Deref)
            {
                // Deref of the same path may alias arbitrarily.
                return true;
            }
            if (projections[i].payload != other.projections[i].payload)
                return false;
        }
        // One is a prefix of the other → they refer to the same or nested memory.
        return true;
    }

    Place decode_place(const air::Air &air, uint32_t place_start, uint32_t proj_len)
    {
        Place p;
        p.local = air.extra_at(place_start);
        p.projections.reserve(proj_len);
        for (uint32_t i = 0; i < proj_len; ++i)
        {
            Projection proj;
            proj.kind = static_cast<ProjectionKind>(air.extra_at(place_start + 1 + 2 * i));
            proj.payload = air.extra_at(place_start + 2 + 2 * i);
            p.projections.push_back(proj);
        }
        return p;
    }

    uint32_t encode_place(air::Air &air, const Place &place)
    {
        std::vector<uint32_t> buf;
        buf.reserve(1 + 2 * place.projections.size());
        buf.push_back(place.local);
        for (const auto &proj : place.projections)
        {
            buf.push_back(static_cast<uint32_t>(proj.kind));
            buf.push_back(proj.payload);
        }
        return air.extra_append(buf.data(), buf.size());
    }

    BorrowOperands decode_borrow(const air::Air &air, uint32_t inst_idx)
    {
        BorrowOperands op;
        const uint32_t start = static_cast<uint32_t>(air.data[inst_idx]);
        const uint32_t place_start = air.extra_at(start);
        const uint32_t place_len = air.extra_at(start + 1);
        op.region = air.extra_at(start + 2);
        op.place = decode_place(air, place_start, place_len);
        op.is_unique = (air.tags[inst_idx] == air::Inst::Tag::borrow_unique);
        return op;
    }

    StoreOperands decode_store(const air::Air &air, uint32_t inst_idx)
    {
        StoreOperands op;
        const uint32_t start = static_cast<uint32_t>(air.data[inst_idx]);
        const uint32_t place_start = air.extra_at(start);
        const uint32_t place_len = air.extra_at(start + 1);
        op.value = air.extra_at(start + 2);
        op.place = decode_place(air, place_start, place_len);
        return op;
    }

    LoadOperands decode_load(const air::Air &air, uint32_t inst_idx)
    {
        LoadOperands op;
        const uint32_t d = static_cast<uint32_t>(air.data[inst_idx]);
        const uint32_t place_start = static_cast<uint32_t>(air.data[inst_idx] >> 32);
        const uint32_t place_len = d;
        op.place = decode_place(air, place_start, place_len);
        return op;
    }

} // namespace cora::safety