#include <cora/CIR/Writer.h>
#include <cstring>

namespace cora::cir {

static constexpr uint32_t kMagic = 0x43495231; // "CIR1"
static constexpr uint32_t kVersion = 1;

template <typename T>
static void write_vector(std::ostream& os, const std::vector<T>& v) {
    uint64_t size = v.size();
    os.write(reinterpret_cast<const char*>(&size), sizeof(size));
    if (size) {
        os.write(reinterpret_cast<const char*>(v.data()), size * sizeof(T));
    }
}

void Writer::write(const CIR& cir, std::ostream& os) {
    // Header
    os.write(reinterpret_cast<const char*>(&kMagic), sizeof(kMagic));
    os.write(reinterpret_cast<const char*>(&kVersion), sizeof(kVersion));

    // SoA instruction arrays
    write_vector(os, cir.tags);
    write_vector(os, cir.data);
    write_vector(os, cir.extra);
    write_vector(os, cir.string_bytes);

    // LazySrcLoc side‑table (sparse)
    uint64_t src_count = cir.lazy_src_locs.size();
    os.write(reinterpret_cast<const char*>(&src_count), sizeof(src_count));
    for (const auto& [idx, loc] : cir.lazy_src_locs) {
        os.write(reinterpret_cast<const char*>(&idx), sizeof(idx));
        os.write(reinterpret_cast<const char*>(&loc), sizeof(loc));
    }
}

} // namespace cora::cir