#include <Cora/CIR/Verifier.h>
#include <sstream>

namespace cora::cir {

bool Verifier::verify(const CIR& cir, std::string& error) {
    // 1. SoA arrays must have the same length.
    if (cir.tags.size() != cir.data.size()) {
        error = "tags and data arrays have different lengths";
        return false;
    }

    // 2. Every instruction that references `extra` must have a valid index.
    for (size_t i = 0; i < cir.tags.size(); ++i) {
        const auto& tag = cir.tags[i];
        const auto  d   = cir.data[i];

        // For tags that store an extra‑index in the low 32 bits.
        if (tag == Inst::Tag::call || tag == Inst::Tag::block ||
            tag == Inst::Tag::loop || tag == Inst::Tag::condbr) {
            uint32_t extra_idx = static_cast<uint32_t>(d & 0xFFFFFFFF);
            if (extra_idx >= cir.extra.size()) {
                std::ostringstream oss;
                oss << "instruction " << i
                    << " references extra index " << extra_idx
                    << " but extra size is " << cir.extra.size();
                error = oss.str();
                return false;
            }
        }
    }

    // 3. String references must lie within `string_bytes`.
    for (size_t i = 0; i < cir.tags.size(); ++i) {
        if (cir.tags[i] == Inst::Tag::string_literal) {
            uint32_t offset = static_cast<uint32_t>(cir.data[i] & 0xFFFFFFFF);
            if (offset >= cir.string_bytes.size()) {
                std::ostringstream oss;
                oss << "instruction " << i
                    << " has string offset " << offset
                    << " but string_bytes size is " << cir.string_bytes.size();
                error = oss.str();
                return false;
            }
            // Index 0 is reserved as a sentinel; a real string must not start at 0.
            if (offset == 0) {
                std::ostringstream oss;
                oss << "instruction " << i
                    << " uses reserved string offset 0";
                error = oss.str();
                return false;
            }
        }
    }

    // 4. Lazy source locations must reference valid instruction indices.
    for (const auto& [idx, loc] : cir.lazy_src_locs) {
        if (idx >= cir.tags.size()) {
            std::ostringstream oss;
            oss << "LazySrcLoc entry refers to instruction " << idx
                << " but only " << cir.tags.size() << " instructions exist";
            error = oss.str();
            return false;
        }
    }

    return true;
}

} // namespace cora::cir