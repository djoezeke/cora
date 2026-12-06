#ifndef CORA_CIR_WRITER_H
#define CORA_CIR_WRITER_H

#include <Cora/CIR/CIR.h>

#include <cstdint>
#include <vector>

namespace cora::cir
{
    class Writer final
    {
    public:
        [[nodiscard]] static std::vector<std::uint8_t> write(
            const CIR &cir, const core::Digest &cache_key);
    };
} // namespace cora::cir

#endif // CORA_CIR_WRITER_H
