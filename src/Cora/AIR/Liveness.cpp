#include "Cora/AIR/Liveness.h"

#include <algorithm>
#include <unordered_set>

namespace cora::air
{

    static constexpr uint32_t kResultDeadBit = 0x8;
    static constexpr uint32_t kOperandShift = 0; // operands 0..2 use bits 0..2

    bool Liveness::result_dead(uint32_t idx) const noexcept
    {
        return idx < tomb_bits.size() && (tomb_bits[idx] & kResultDeadBit) != 0;
    }

    bool Liveness::operand_dies(uint32_t idx, uint32_t op) const noexcept
    {
        if (op >= 3)
        {
            // Consult big_tomb_extra.
            auto it = big_tomb_extra_index.find(idx);
            if (it == big_tomb_extra_index.end())
                return false;
            uint32_t word = it->second + (op / 31);
            uint32_t bit = op % 31;
            if (word >= big_tomb_extra.size())
                return false;
            return (big_tomb_extra[word] & (1u << bit)) != 0;
        }
        if (idx >= tomb_bits.size())
            return false;
        return (tomb_bits[idx] & (1u << (kOperandShift + op))) != 0;
    }

    void Liveness::analyse(const Air &air)
    {
        tomb_bits.assign(air.tags.size(), 0);
        big_tomb_extra.clear();
        big_tomb_extra_index.clear();

        // Reference count per instruction (used to detect dead results).
        std::vector<uint32_t> refcount(air.tags.size(), 0);

        // Very small def/use model: extract operand indices from payloads.
        auto get_operands = [&](uint32_t i)
        {
            std::vector<uint32_t> ops;
            const auto &d = air.data[i];
            const auto t = air.tags[i];
            switch (t)
            {
            // Binary ops: two operands in the Data halves.
            case Inst::Tag::add_safe:
            case Inst::Tag::add_wrap:
            case Inst::Tag::add_sat:
            case Inst::Tag::add:
            case Inst::Tag::sub_safe:
            case Inst::Tag::sub_wrap:
            case Inst::Tag::sub_sat:
            case Inst::Tag::sub:
            case Inst::Tag::mul_safe:
            case Inst::Tag::mul_wrap:
            case Inst::Tag::mul_sat:
            case Inst::Tag::mul:
            case Inst::Tag::div:
            case Inst::Tag::rem:
            case Inst::Tag::bit_and:
            case Inst::Tag::bit_or:
            case Inst::Tag::bit_xor:
            case Inst::Tag::shl:
            case Inst::Tag::shr:
            case Inst::Tag::eq:
            case Inst::Tag::neq:
            case Inst::Tag::lt:
            case Inst::Tag::lte:
            case Inst::Tag::gt:
            case Inst::Tag::gte:
                ops.push_back(lo32(d));
                ops.push_back(hi32(d));
                break;
            case Inst::Tag::neg:
            case Inst::Tag::not_:
            case Inst::Tag::len:
                ops.push_back(lo32(d));
                break;
            default:
                break;
            }
            return ops;
        };

        // Seed refcounts from uses.
        for (uint32_t i = 0; i < air.tags.size(); ++i)
        {
            for (uint32_t op : get_operands(i))
            {
                if (op < refcount.size())
                    refcount[op]++;
            }
        }

        // Mark dead results: instruction whose result is never referenced.
        for (uint32_t i = 0; i < air.tags.size(); ++i)
        {
            if (refcount[i] == 0)
            {
                tomb_bits[i] |= kResultDeadBit;
            }
        }

        // Straight-line last-use detection: for each operand, mark bit if
        // the operand is not used again in any later instruction.
        // (Full CFG-aware version tracked per-block; this is a conservative
        //  approximation suitable for straight-line code and single-use values.)
        std::unordered_map<uint32_t, uint32_t> last_use;
        for (uint32_t i = 0; i < air.tags.size(); ++i)
        {
            for (uint32_t op : get_operands(i))
            {
                last_use[op] = i;
            }
        }
        for (uint32_t i = 0; i < air.tags.size(); ++i)
        {
            auto ops = get_operands(i);
            for (uint32_t k = 0; k < ops.size(); ++k)
            {
                if (last_use[ops[k]] == i)
                {
                    if (k < 3)
                    {
                        tomb_bits[i] |= (1u << k);
                    }
                    else
                    {
                        auto &start = big_tomb_extra_index[i];
                        if (!start && !big_tomb_extra_index.count(i))
                        {
                            start = static_cast<uint32_t>(big_tomb_extra.size());
                            big_tomb_extra.push_back(0);
                        }
                        uint32_t word = start + k / 31;
                        if (word >= big_tomb_extra.size())
                            big_tomb_extra.resize(word + 1, 0);
                        big_tomb_extra[word] |= (1u << (k % 31));
                    }
                }
            }
        }
    }

} // namespace cora::air