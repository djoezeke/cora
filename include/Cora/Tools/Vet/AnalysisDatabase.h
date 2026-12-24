/**
 * @file AnalysisDatabase.h
 * @brief Thread-safe, sharded, content-addressed cache for analysis facts and
 *        findings.
 */
#ifndef CORA_TOOLS_VET_ANALYSIS_DATABASE_H
#define CORA_TOOLS_VET_ANALYSIS_DATABASE_H

#include <Cora/Tools/Vet/AnalysisRule.h>

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace cora::vet {

/// @brief A 128-bit content hash used as the primary cache key.
struct ContentHash {
    std::uint64_t lo = 0;
    std::uint64_t hi = 0;

    [[nodiscard]] constexpr bool operator==(const ContentHash& other) const noexcept {
        return lo == other.lo && hi == other.hi;
    }
    [[nodiscard]] constexpr bool operator!=(const ContentHash& other) const noexcept {
        return !(*this == other);
    }
};

/// @brief Computes a deterministic 128-bit content hash (FNV-1a + mixing).
[[nodiscard]] ContentHash hash_bytes(std::string_view bytes) noexcept;

/// @brief Combines two content hashes deterministically.
[[nodiscard]] ContentHash hash_combine(ContentHash left,
                                       ContentHash right) noexcept;

/// @brief Hash of a basic scalar mixed into a ContentHash.
[[nodiscard]] ContentHash hash_value(std::uint64_t value,
                                     ContentHash seed = {}) noexcept;

/// @brief Cache key: a content hash plus a pass/rule signature.
struct AnalysisKey {
    ContentHash content{};
    std::string pass;

    [[nodiscard]] bool operator==(const AnalysisKey& other) const noexcept {
        return content == other.content && pass == other.pass;
    }
};

struct AnalysisKeyHash {
    [[nodiscard]] std::size_t operator()(const AnalysisKey& key) const noexcept;
};

/// @brief Stored analysis results for one file or declaration.
struct CachedResult {
    std::vector<Finding> findings;
    std::unordered_map<std::string, std::string> facts;
};

/// @brief Sharded concurrent analysis cache.
///
/// Keys are content-addressed so parallel compilations may share a database
/// safely. Each of the 32 shards has its own mutex, keeping contention low
/// across worker threads.
class AnalysisDatabase {
   public:
    static constexpr std::size_t shard_count = 32;

    struct Stats {
        std::uint64_t hits = 0;
        std::uint64_t misses = 0;
        std::uint64_t stores = 0;
        std::uint64_t lookups = 0;
        std::uint64_t fact_reads = 0;
        std::uint64_t fact_writes = 0;
    };

    AnalysisDatabase() = default;
    AnalysisDatabase(const AnalysisDatabase&) = delete;
    AnalysisDatabase& operator=(const AnalysisDatabase&) = delete;

    /// @brief Stores or replaces a cached result.
    void store(const AnalysisKey& key, CachedResult result);

    /// @brief Returns a cached result and records a hit/miss.
    [[nodiscard]] std::optional<CachedResult> lookup(const AnalysisKey& key) const;

    /// @brief Convenience overload using a raw content hash and pass name.
    void store(ContentHash content, std::string_view pass, CachedResult result);
    [[nodiscard]] std::optional<CachedResult> lookup(ContentHash content,
                                                     std::string_view pass) const;

    /// @brief Stores only findings.
    void store_findings(const AnalysisKey& key, std::vector<Finding> findings);
    [[nodiscard]] std::optional<std::vector<Finding>> lookup_findings(
        const AnalysisKey& key) const;

    /// @brief Writes a named fact into an entry.
    void set_fact(const AnalysisKey& key, std::string name, std::string value);

    /// @brief Reads a named fact from an entry.
    [[nodiscard]] std::optional<std::string> get_fact(
        const AnalysisKey& key, std::string_view name) const;

    /// @brief Returns true when an entry for `key` exists.
    [[nodiscard]] bool contains(const AnalysisKey& key) const;

    /// @brief Removes every entry.
    void clear();

    /// @brief Returns the number of live entries across all shards.
    [[nodiscard]] std::size_t size() const;

    /// @brief Returns a snapshot of cache statistics.
    [[nodiscard]] Stats stats() const noexcept;

   private:
    struct Shard {
        mutable std::mutex mutex;
        std::unordered_map<AnalysisKey, CachedResult, AnalysisKeyHash> entries;
    };

    [[nodiscard]] Shard& shardFor(const AnalysisKey& key) noexcept;
    [[nodiscard]] const Shard& shardFor(const AnalysisKey& key) const noexcept;
    [[nodiscard]] static std::size_t shardIndex(const AnalysisKey& key) noexcept;

    mutable std::array<Shard, shard_count> shards_{};
    mutable std::atomic<std::uint64_t> hits_{0};
    mutable std::atomic<std::uint64_t> misses_{0};
    mutable std::atomic<std::uint64_t> stores_{0};
    mutable std::atomic<std::uint64_t> lookups_{0};
    mutable std::atomic<std::uint64_t> fact_reads_{0};
    mutable std::atomic<std::uint64_t> fact_writes_{0};
};

}  // namespace cora::vet

#endif  // CORA_TOOLS_VET_ANALYSIS_DATABASE_H
