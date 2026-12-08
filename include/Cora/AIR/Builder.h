#ifndef CORA_AIR_BUILDER_H
#define CORA_AIR_BUILDER_H

#include <Cora/AIR/AIR.h>

#include <cstdint>
#include <cstring>
#include <span>
#include <string_view>
#include <vector>

namespace cora::air
{

    class AirBuilder
    {
    public:
        explicit AirBuilder(Air &air) : air_(air) {}

        // ---- block management -----------------------------------------------
        uint32_t begin_block() { return air_.begin_block(); }
        void end_block(uint32_t id, TerminatorKind t,
                       std::initializer_list<uint32_t> payload = {})
        {
            air_.end_block(id, t, payload);
        }

        // ---- locals ---------------------------------------------------------
        InstRef local(TypeId ty, uint32_t flags = 0)
        {
            return air_.push(Inst::Tag::local, pack32(flags, ty));
        }

        // ---- literals -------------------------------------------------------
        InstRef int_lit(uint64_t v) { return air_.push(Inst::Tag::int_literal, v); }
        InstRef bool_lit(bool v) { return air_.push(Inst::Tag::bool_literal, v ? 1 : 0); }
        InstRef float_lit(double v)
        {
            uint64_t bits;
            static_assert(sizeof(bits) == sizeof(v));
            std::memcpy(&bits, &v, sizeof(bits));
            return air_.push(Inst::Tag::float_literal, bits);
        }
        InstRef string_lit(std::string_view s)
        {
            uint32_t off = air_.intern_string(s);
            return air_.push(Inst::Tag::string_literal, off);
        }

        // ---- places ---------------------------------------------------------
        InstRef place_begin(TypeId ty)
        {
            return local(ty);
        }
        InstRef place_project(InstRef base, std::span<const uint32_t> proj)
        {
            uint32_t start = air_.extra_append(proj.data(), proj.size());
            return air_.push(Inst::Tag::place_proj,
                             pack32(base.index, start) |
                                 (static_cast<uint64_t>(proj.size()) << 32));
        }

        // ---- memory ---------------------------------------------------------
        InstRef load(uint32_t place_start, uint32_t place_len)
        {
            return air_.push(Inst::Tag::load, pack32(place_start, place_len));
        }
        InstRef store(uint32_t place_start, uint32_t place_len, InstRef value)
        {
            uint32_t start = air_.extra_append(place_start);
            air_.extra_append(place_len);
            air_.extra_append(value.index);
            return air_.push(Inst::Tag::store, start);
        }

        // ---- borrow ops (semantics live in Cora/Safety) ---------------------
        InstRef borrow_shared(uint32_t place_start, uint32_t place_len, uint32_t region)
        {
            uint32_t start = air_.extra_append(place_start);
            air_.extra_append(place_len);
            air_.extra_append(region);
            return air_.push(Inst::Tag::borrow_shared, start);
        }
        InstRef borrow_unique(uint32_t place_start, uint32_t place_len, uint32_t region)
        {
            uint32_t start = air_.extra_append(place_start);
            air_.extra_append(place_len);
            air_.extra_append(region);
            return air_.push(Inst::Tag::borrow_unique, start);
        }
        InstRef loan(uint32_t loan_idx) { return air_.push(Inst::Tag::loan, loan_idx); }
        InstRef region_live(uint32_t reg) { return air_.push(Inst::Tag::region_live, reg); }

        // ---- arithmetic -----------------------------------------------------
        InstRef bin(Inst::Tag tag, InstRef lhs, InstRef rhs)
        {
            return air_.push(tag, pack32(lhs.index, rhs.index));
        }
        InstRef unary(Inst::Tag tag, InstRef v)
        {
            return air_.push(tag, v.index);
        }
        InstRef cast(TypeId from, TypeId to, InstRef v)
        {
            return air_.push(Inst::Tag::cast, pack32(from, to) | (static_cast<uint64_t>(v.index) << 32));
        }

        // ---- calls ----------------------------------------------------------
        InstRef call(InstRef callee, std::span<InstRef> args)
        {
            uint32_t start = static_cast<uint32_t>(air_.extra.size());
            for (auto a : args)
                air_.extra_append(a.index);
            return air_.push(Inst::Tag::call,
                             pack32(callee.index, start) |
                                 (static_cast<uint64_t>(args.size()) << 32));
        }

        // ---- aggregates -----------------------------------------------------
        InstRef aggregate(uint32_t kind, std::span<InstRef> fields)
        {
            uint32_t start = static_cast<uint32_t>(air_.extra.size());
            for (auto f : fields)
                air_.extra_append(f.index);
            return air_.push(Inst::Tag::aggregate_init,
                             pack32(kind, start) |
                                 (static_cast<uint64_t>(fields.size()) << 32));
        }
        InstRef extract(InstRef agg, uint32_t field)
        {
            return air_.push(Inst::Tag::extract_field, pack32(agg.index, field));
        }
        InstRef length(InstRef agg)
        {
            return air_.push(Inst::Tag::len, agg.index);
        }

        Air &air() noexcept { return air_; }

    private:
        Air &air_;
    };

} // namespace cora::air

#endif // CORA_AIR_BUILDER_H
