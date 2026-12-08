#include <Cora/AIR/Writer.h>

#include <cstring>

namespace cora::air
{

    static constexpr uint32_t kMagic = 0x41495231; // "AIR1"
    static constexpr uint32_t kVersion = 1;

    template <typename T>
    static void wr_vec(std::ostream &os, const std::vector<T> &v)
    {
        uint64_t n = v.size();
        os.write(reinterpret_cast<const char *>(&n), sizeof(n));
        if (n)
            os.write(reinterpret_cast<const char *>(v.data()), n * sizeof(T));
    }

    void AirWriter::write(const Air &air, std::ostream &os)
    {
        os.write(reinterpret_cast<const char *>(&kMagic), sizeof(kMagic));
        os.write(reinterpret_cast<const char *>(&kVersion), sizeof(kVersion));

        wr_vec(os, air.tags);
        wr_vec(os, air.data);
        wr_vec(os, air.extra);
        wr_vec(os, air.blocks);

        // Types
        uint32_t tn = air.types.size();
        os.write(reinterpret_cast<const char *>(&tn), sizeof(tn));
        for (const auto &t : air.types.all())
        {
            os.write(reinterpret_cast<const char *>(&t), sizeof(Type));
        }

        wr_vec(os, air.string_bytes);
    }

} // namespace cora::air