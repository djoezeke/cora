#ifndef CORA_AIR_INST_H
#define CORA_AIR_INST_H

#include <cstdint>

namespace cora::air
{

    // ===========================================================================
    // Inst — 9-byte logical instruction (1 byte tag + 8 bytes data)
    // ===========================================================================
    struct Inst
    {
        enum class Tag : uint8_t
        {
            // ---- constants ----
            int_literal,    // data = u64 value
            float_literal,  // data = u64 bits
            bool_literal,   // data = u8 (0/1)
            string_literal, // data = u32 offset into string pool
            constant,       // data = u32 const-pool index

            // ---- locals & memory ----
            local,      // data = {u32 type_idx, u32 flags}
            load,       // data = {u32 place_start, u32 place_len}
            store,      // data = {u32 place_start, u32 place_len, u32 value}
            place_proj, // data = {u32 base_place, u32 proj_start, u32 proj_len}

            // ---- borrow ops (semantics defined by Cora/Safety) ----
            borrow_shared, // data = {u32 place_start, u32 place_len, u32 region}
            borrow_unique, // data = {u32 place_start, u32 place_len, u32 region}
            loan,          // data = u32 loan_idx       (opaque to AIR)
            region_live,   // data = u32 region_idx     (opaque to AIR)

            // ---- arithmetic (safe family) ----
            add_safe,
            add_wrap,
            add_sat,
            add,
            sub_safe,
            sub_wrap,
            sub_sat,
            sub,
            mul_safe,
            mul_wrap,
            mul_sat,
            mul,
            div,
            rem,

            // ---- bitwise ----
            bit_and,
            bit_or,
            bit_xor,
            shl,
            shr,

            // ---- comparisons ----
            eq,
            neq,
            lt,
            lte,
            gt,
            gte,

            // ---- unary ----
            neg,
            not_,
            cast, // data = {u32 from_ty, u32 to_ty, u32 value}

            // ---- calls & aggregates ----
            call,           // data = {u32 callee, u32 arg_start, u32 arg_count}
            aggregate_init, // data = {u32 kind, u32 field_start, u32 field_count}
            extract_field,  // data = {u32 aggregate, u32 field_idx}
            len,            // data = u32 aggregate

            // ---- sentinel ----
            invalid,
        };

        using Data = uint64_t;

        static const char *tag_name(Tag tag) noexcept;
    };

    // Convenience bit-field extractors (all payloads are 32-bit halves).
    constexpr uint32_t lo32(Inst::Data d) noexcept
    {
        return static_cast<uint32_t>(d & 0xFFFFFFFFu);
    }
    constexpr uint32_t hi32(Inst::Data d) noexcept
    {
        return static_cast<uint32_t>(d >> 32);
    }

    // Pack two 32-bit halves into one Data.
    constexpr Inst::Data pack32(uint32_t hi, uint32_t lo) noexcept
    {
        return (static_cast<uint64_t>(hi) << 32) | lo;
    }

} // namespace cora::air

#endif // CORA_AIR_INST_H
