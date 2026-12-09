#ifndef CORA_SUPPORT_SOURCELOCATION_H
#define CORA_SUPPORT_SOURCELOCATION_H

#include <cstdint>

namespace cora::core
{

    using FileID = std::uint32_t;
    inline constexpr FileID INVALID_FILE_ID = 0;

    struct SourceSpan
    {
        FileID file_id = INVALID_FILE_ID;
        std::uint32_t start_offset = 0;
        std::uint32_t end_offset = 0;

        [[nodiscard]] bool is_valid() const noexcept
        {
            return file_id != INVALID_FILE_ID;
        }
    };

} // namespace cora::core

#endif // CORA_SUPPORT_SOURCELOCATION_H
