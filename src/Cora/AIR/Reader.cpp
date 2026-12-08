#include <Cora/AIR/Reader.h>

#include <cstring>
#include <stdexcept>

namespace cora::air
{

    static constexpr uint32_t kMagic = 0x41495231;
    static constexpr uint32_t kVersion = 1;

    template <typename T>
    static std::vector<T> rd_vec(std::istream &is)
    {
        uint64_t n;
        is.read(reinterpret_cast<char *>(&n), sizeof(n));
        std::vector<T> v(n);
        if (n)
            is.read(reinterpret_cast<char *>(v.data()), n * sizeof(T));
        return v;
    }

    Air AirReader::read(std::istream &is)
    {
        uint32_t magic, ver;
        is.read(reinterpret_cast<char *>(&magic), sizeof(magic));
        is.read(reinterpret_cast<char *>(&ver), sizeof(ver));
        if (magic != kMagic || ver != kVersion)
            throw std::runtime_error("bad AIR file");

        Air air;
        air.tags = rd_vec<Inst::Tag>(is);
        air.data = rd_vec<Inst::Data>(is);
        air.extra = rd_vec<uint32_t>(is);
        air.blocks = rd_vec<Block>(is);

        uint32_t tn = 0;
        is.read(reinterpret_cast<char *>(&tn), sizeof(tn));
        auto &types = air.types.all_mut();
        types.resize(tn);
        for (uint32_t i = 0; i < tn; ++i)
        {
            is.read(reinterpret_cast<char *>(&types[i]), sizeof(Type));
        }

        air.string_bytes = rd_vec<uint8_t>(is);
        // Rebuild string_table from the interned pool.
        air.string_table.clear();
        uint32_t start = 0;
        while (start < air.string_bytes.size())
        {
            uint32_t end = start;
            while (end < air.string_bytes.size() && air.string_bytes[end] != '\0')
                ++end;
            if (end < air.string_bytes.size())
            {
                std::string_view sv(
                    reinterpret_cast<const char *>(air.string_bytes.data() + start),
                    end - start);
                air.string_table.emplace(sv, start);
            }
            start = end + 1;
        }
        return air;
    }

} // namespace cora::air