#ifndef CORA_AIR_LIVENESS_H
#define CORA_AIR_LIVENESS_H

#include <Cora/AIR/AIR.h>

#include <cstdint>
#include <unordered_map>
#include <vector>

namespace cora::air
{

    // Zig-style tomb-bit liveness analysis, value-only (no region tracking).
    class Liveness
    {
    public:
        // 4 bits per instruction:
        //   bit 3 = instruction dead (unreferenced result)
        //   bits 2..0 = operands 0..2 die after this instruction
        std::vector<uint32_t> tomb_bits;

        // Big-tomb overflow for >3 operands or non-linear operand kills.
        std::unordered_map<uint32_t, uint32_t> big_tomb_extra_index;
        std::vector<uint32_t> big_tomb_extra;

        void analyse(const Air &air);

        // Query helpers -----------------------------------------------
        bool result_dead(uint32_t inst_idx) const noexcept;
        bool operand_dies(uint32_t inst_idx, uint32_t operand_idx) const noexcept;
    };

} // namespace cora::air

#endif // CORA_AIR_LIVENESS_H
