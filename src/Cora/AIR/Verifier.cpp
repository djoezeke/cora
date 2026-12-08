#include <sstream>

#include "Cora/AIR/Verifier.h"

namespace cora::air
{

    bool AirVerifier::verify(const Air &air, std::string &error)
    {
        if (air.tags.size() != air.data.size())
        {
            error = "tags and data arrays differ in length";
            return false;
        }

        if (air.string_bytes.empty() || air.string_bytes[0] != '\0')
        {
            error = "string_bytes must start with sentinel '\\0'";
            return false;
        }

        for (uint32_t bi = 0; bi < air.blocks.size(); ++bi)
        {
            const auto &b = air.blocks[bi];
            if (b.first_inst + b.inst_count > air.tags.size())
            {
                std::ostringstream oss;
                oss << "block " << bi << " instruction range out of bounds";
                error = oss.str();
                return false;
            }
            if (b.term_extra > air.extra.size())
            {
                std::ostringstream oss;
                oss << "block " << bi << " terminator extra out of bounds";
                error = oss.str();
                return false;
            }
        }

        // Validate that borrow ops reference in-bounds extra indices.
        for (uint32_t i = 0; i < air.tags.size(); ++i)
        {
            const auto t = air.tags[i];
            if (t == Inst::Tag::borrow_shared || t == Inst::Tag::borrow_unique)
            {
                uint32_t start = static_cast<uint32_t>(air.data[i]);
                if (start + 3 > air.extra.size())
                {
                    std::ostringstream oss;
                    oss << "borrow at " << i << " references extra[" << start
                        << "..+3] but extra size is " << air.extra.size();
                    error = oss.str();
                    return false;
                }
            }
        }

        return true;
    }

} // namespace cora::air