#pragma once

#include <Cora/AIR/AIR.h>

#include <cstdint>
#include <vector>

namespace cora::safety
{

    // ===========================================================================
    // Places — the memory locations borrow checking operates on.
    //
    // A place is a local variable plus a sequence of projections (field access,
    // dereference, index, downcast). Places are stored in AIR's `extra` pool per
    // the contract documented in SafetyInfo.h.
    // ===========================================================================

    enum class ProjectionKind : uint8_t
    {
        Field = 0,    // payload = field index
        Deref = 1,    // payload = 0
        Index = 2,    // payload = value operand inst index
        Downcast = 3, // payload = variant index
    };

    struct Projection
    {
        ProjectionKind kind = ProjectionKind::Field;
        uint32_t payload = 0;
    };

    struct Place
    {
        uint32_t local = 0;
        std::vector<Projection> projections;

        // Prefix relation: `this` is a prefix of `other` (i.e. this place is
        // a less-projected view of the same memory).
        bool is_prefix_of(const Place &other) const noexcept;

        // Structural equality.
        bool equals(const Place &other) const noexcept;

        // Conservative aliasing: two places may refer to overlapping memory.
        bool may_overlap_with(const Place &other) const noexcept;
    };

    // ---- codec ---------------------------------------------------------------
    // Decode a place from AIR's extra pool. `proj_len` is the number of projections
    // (each takes two u32s: kind + payload).
    Place decode_place(const air::Air &air, uint32_t place_start, uint32_t proj_len);

    // Encode a place into AIR's extra pool. Returns the offset where the encoding
    // begins (a valid `place_start` for later decode_place).
    uint32_t encode_place(air::Air &air, const Place &place);

    // ---- borrow instruction decoding ----------------------------------------
    struct BorrowOperands
    {
        Place place;
        uint32_t region = 0; // RegionId (opaque here; interpreted by Region)
        bool is_unique = false;
    };

    BorrowOperands decode_borrow(const air::Air &air, uint32_t inst_idx);

    // ---- store instruction decoding ----------------------------------------
    struct StoreOperands
    {
        Place place;
        uint32_t value = 0; // InstRef::index of the stored value
    };

    StoreOperands decode_store(const air::Air &air, uint32_t inst_idx);

    // ---- load instruction decoding -----------------------------------------
    struct LoadOperands
    {
        Place place;
    };

    LoadOperands decode_load(const air::Air &air, uint32_t inst_idx);

} // namespace cora::safety