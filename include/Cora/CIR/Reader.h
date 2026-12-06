#ifndef CORA_CIR_READER_H
#define CORA_CIR_READER_H

#include <Cora/CIR/CIR.h>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace cora::cir
{
    class Reader final
    {
    public:
        [[nodiscard]] static std::optional<CIR> read(
            const std::vector<std::uint8_t> &bytes,
            const core::Digest &expected_cache_key,
            std::string *error = nullptr);
    };
} // namespace cora::cir

#endif // CORA_CIR_READER_H
