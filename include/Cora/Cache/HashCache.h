#pragma once

#include <Cora/Cache/Hash.h>

#include <cstdint>
#include <filesystem>
#include <optional>

namespace cora::cache
{
    /**
     * @brief Two-tier content-hash cache backed by per-file hint entries in `h/`.
     *
     * Hints store `(mtime_sec, mtime_nsec, inode, size, hash)` and are committed
     * atomically via `t/` + durable rename. Timestamps never enter cache keys.
     */
    class HashCache
    {
    public:
        explicit HashCache(std::filesystem::path cache_root);

        /**
         * @brief Returns the BLAKE3 content hash for `path`, consulting and
         *        updating the hint cache.
         * @throws support::CacheError if `path` cannot be read.
         */
        [[nodiscard]] Hash content_hash(const std::filesystem::path &path);

        /**
         * @brief Non-throwing variant returning `std::nullopt` if `path` fails.
         */
        [[nodiscard]] std::optional<Hash>
        try_content_hash(const std::filesystem::path &path);

        /// @brief Returns the hint file path under `h/` for `path`.
        [[nodiscard]] std::filesystem::path
        hint_path_for(const std::filesystem::path &path) const;

    private:
        std::filesystem::path cache_root_;
    };
} // namespace cora::cache
