#include <cora/CIR/Reader.h>
#include <stdexcept>

namespace cora::cir {

static constexpr uint32_t kMagic = 0x43495231;
static constexpr uint32_t kVersion = 1;

template <typename T>
static std::vector<T> read_vector(std::istream& is) {
    uint64_t size;
    is.read(reinterpret_cast<char*>(&size), sizeof(size));
    std::vector<T> v(size);
    if (size) {
        is.read(reinterpret_cast<char*>(v.data()), size * sizeof(T));
    }
    return v;
}

void Reader::read(CIR& cir, std::istream& is) {
    uint32_t magic, version;
    is.read(reinterpret_cast<char*>(&magic), sizeof(magic));
    is.read(reinterpret_cast<char*>(&version), sizeof(version));
    if (magic != kMagic || version != kVersion) {
        throw std::runtime_error("invalid CIR file");
    }

    cir.tags = read_vector<Inst::Tag>(is);
    cir.data = read_vector<Inst::Data>(is);
    cir.extra = read_vector<uint32_t>(is);
    cir.string_bytes = read_vector<uint8_t>(is);

    uint64_t src_count;
    is.read(reinterpret_cast<char*>(&src_count), sizeof(src_count));
    for (uint64_t i = 0; i < src_count; ++i) {
        uint32_t idx;
        LazySrcLoc loc;
        is.read(reinterpret_cast<char*>(&idx), sizeof(idx));
        is.read(reinterpret_cast<char*>(&loc), sizeof(loc));
        cir.lazy_src_locs[idx] = loc;
    }

    // Rebuild the string_table from the already‑interned pool.
    // (The table is only needed for further interning; we can reconstruct it
    //  lazily, but for completeness we rebuild it here.)
    cir.string_table.clear();
    uint32_t start = 0;
    while (start < cir.string_bytes.size()) {
        // Strings are null‑terminated, so find the next '\0'.
        uint32_t end = start;
        while (end < cir.string_bytes.size() && cir.string_bytes[end] != '\0') {
            ++end;
        }
        if (end < cir.string_bytes.size()) { // found terminator
            std::string_view sv(
                reinterpret_cast<const char*>(cir.string_bytes.data() + start),
                end - start);
            cir.string_table.emplace(sv, start);
        }
        start = end + 1; // skip the null terminator
    }

}

} // namespace cora::cir