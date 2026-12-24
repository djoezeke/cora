/**
 * @file AnalysisDatabase.cpp
 * @brief Implements the sharded content-addressed cache.
 */
#include <Cora/Tools/Vet/AnalysisDatabase.h>

#include <limits>

namespace cora::vet {
namespace {

constexpr std::uint64_t kFnvOffset = 14695981039346656037ULL;
constexpr std::uint64_t kFnvPrime = 1099511628211ULL;

[[nodiscard]] constexpr std::uint64_t fnv1a(std::string_view bytes,
                                            std::uint64_t seed) noexcept {
    std::uint64_t hash = seed;
    for (const char ch : bytes) {
        hash ^= static_cast<unsigned char>(ch);
        hash *= kFnvPrime;
    }
    return hash;
}

[[nodiscard]] constexpr std::uint64_t splitmix64(std::uint64_t value) noexcept {
    value += 0x9e3779b97f4a7c15ULL;
    value = (value ^ (value >> 30U)) * 0xbf58476d1ce4e5b9ULL;
    value = (value ^ (value >> 27U)) * 0x94d049bb133111ebULL;
    return value ^ (value >> 31U);
}

}  // namespace

ContentHash hash_bytes(std::string_view bytes) noexcept {
    const std::uint64_t lo = fnv1a(bytes, kFnvOffset);
    std::uint64_t hi = fnv1a(bytes, 0xcbf29ce484222325ULL ^
                                        static_cast<std::uint64_t>(bytes.size()));
    hi ^= splitmix64(lo ^ (static_cast<std::uint64_t>(bytes.size()) << 32U));
    return ContentHash{lo, hi};
}

ContentHash hash_combine(ContentHash left, ContentHash right) noexcept {
    return ContentHash{
        splitmix64(left.lo ^ (right.lo + 0x9e3779b97f4a7c15ULL)),
        splitmix64(left.hi ^ (right.hi + 0xbf58476d1ce4e5b9ULL)),
    };
}

ContentHash hash_value(std::uint64_t value, ContentHash seed) noexcept {
    return ContentHash{
        splitmix64(seed.lo ^ splitmix64(value)),
        splitmix64(seed.hi ^ splitmix64(value ^ 0x9e3779b97f4a7c15ULL)),
    };
}

std::size_t AnalysisKeyHash::operator()(const AnalysisKey& key) const noexcept {
    std::uint64_t hash = splitmix64(key.content.lo);
    hash ^= splitmix64(key.content.hi + 0x9e3779b97f4a7c15ULL);
    hash ^= splitmix64(fnv1a(key.pass, kFnvOffset));
    return static_cast<std::size_t>(hash);
}

AnalysisDatabase::Shard& AnalysisDatabase::shardFor(
    const AnalysisKey& key) noexcept {
    return shards_[shardIndex(key)];
}

const AnalysisDatabase::Shard& AnalysisDatabase::shardFor(
    const AnalysisKey& key) const noexcept {
    return shards_[shardIndex(key)];
}

std::size_t AnalysisDatabase::shardIndex(const AnalysisKey& key) noexcept {
    std::uint64_t hash = splitmix64(key.content.lo ^
                                   (key.content.hi << 1U));
    hash ^= fnv1a(key.pass, kFnvOffset);
    return static_cast<std::size_t>(hash & (shard_count - 1));
}

void AnalysisDatabase::store(const AnalysisKey& key, CachedResult result) {
    Shard& shard = shardFor(key);
    std::lock_guard<std::mutex> lock(shard.mutex);
    shard.entries.insert_or_assign(key, std::move(result));
    stores_.fetch_add(1, std::memory_order_relaxed);
}

std::optional<CachedResult> AnalysisDatabase::lookup(
    const AnalysisKey& key) const {
    lookups_.fetch_add(1, std::memory_order_relaxed);
    const Shard& shard = shardFor(key);
    std::lock_guard<std::mutex> lock(shard.mutex);
    const auto found = shard.entries.find(key);
    if (found == shard.entries.end()) {
        misses_.fetch_add(1, std::memory_order_relaxed);
        return std::nullopt;
    }
    hits_.fetch_add(1, std::memory_order_relaxed);
    return found->second;
}

void AnalysisDatabase::store(ContentHash content, std::string_view pass,
                             CachedResult result) {
    store(AnalysisKey{content, std::string(pass)}, std::move(result));
}

std::optional<CachedResult> AnalysisDatabase::lookup(
    ContentHash content, std::string_view pass) const {
    return lookup(AnalysisKey{content, std::string(pass)});
}

void AnalysisDatabase::store_findings(const AnalysisKey& key,
                                      std::vector<Finding> findings) {
    Shard& shard = shardFor(key);
    std::lock_guard<std::mutex> lock(shard.mutex);
    CachedResult& entry = shard.entries[key];
    entry.findings = std::move(findings);
    stores_.fetch_add(1, std::memory_order_relaxed);
}

std::optional<std::vector<Finding>> AnalysisDatabase::lookup_findings(
    const AnalysisKey& key) const {
    const auto result = lookup(key);
    if (!result) {
        return std::nullopt;
    }
    return result->findings;
}

void AnalysisDatabase::set_fact(const AnalysisKey& key, std::string name,
                                std::string value) {
    if (name.empty()) {
        return;
    }
    Shard& shard = shardFor(key);
    std::lock_guard<std::mutex> lock(shard.mutex);
    shard.entries[key].facts.insert_or_assign(std::move(name), std::move(value));
    fact_writes_.fetch_add(1, std::memory_order_relaxed);
}

std::optional<std::string> AnalysisDatabase::get_fact(
    const AnalysisKey& key, std::string_view name) const {
    fact_reads_.fetch_add(1, std::memory_order_relaxed);
    const Shard& shard = shardFor(key);
    std::lock_guard<std::mutex> lock(shard.mutex);
    const auto entry = shard.entries.find(key);
    if (entry == shard.entries.end()) {
        return std::nullopt;
    }
    const auto fact = entry->second.facts.find(std::string(name));
    if (fact == entry->second.facts.end()) {
        return std::nullopt;
    }
    return fact->second;
}

bool AnalysisDatabase::contains(const AnalysisKey& key) const {
    const Shard& shard = shardFor(key);
    std::lock_guard<std::mutex> lock(shard.mutex);
    return shard.entries.contains(key);
}

void AnalysisDatabase::clear() {
    for (Shard& shard : shards_) {
        std::lock_guard<std::mutex> lock(shard.mutex);
        shard.entries.clear();
    }
    hits_.store(0, std::memory_order_relaxed);
    misses_.store(0, std::memory_order_relaxed);
    stores_.store(0, std::memory_order_relaxed);
    lookups_.store(0, std::memory_order_relaxed);
    fact_reads_.store(0, std::memory_order_relaxed);
    fact_writes_.store(0, std::memory_order_relaxed);
}

std::size_t AnalysisDatabase::size() const {
    std::size_t total = 0;
    for (const Shard& shard : shards_) {
        std::lock_guard<std::mutex> lock(shard.mutex);
        total += shard.entries.size();
    }
    return total;
}

AnalysisDatabase::Stats AnalysisDatabase::stats() const noexcept {
    Stats result;
    result.hits = hits_.load(std::memory_order_relaxed);
    result.misses = misses_.load(std::memory_order_relaxed);
    result.stores = stores_.load(std::memory_order_relaxed);
    result.lookups = lookups_.load(std::memory_order_relaxed);
    result.fact_reads = fact_reads_.load(std::memory_order_relaxed);
    result.fact_writes = fact_writes_.load(std::memory_order_relaxed);
    return result;
}

}  // namespace cora::vet
