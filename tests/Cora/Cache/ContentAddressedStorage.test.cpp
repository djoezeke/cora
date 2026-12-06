#include <Cora/Support/ContentAddressedStorage.h>
#include <Cora/Support/SHA256.h>

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace
{
    namespace fs = std::filesystem;

    struct TemporaryCache final
    {
        fs::path root = fs::temp_directory_path() /
                        ("cora-cache-test-" +
                         std::to_string(std::chrono::steady_clock::now()
                                            .time_since_epoch()
                                            .count()));

        TemporaryCache() = default;

        ~TemporaryCache()
        {
            std::error_code error;
            fs::remove_all(root, error);
        }

        TemporaryCache(const TemporaryCache &) = delete;
        TemporaryCache &operator=(const TemporaryCache &) = delete;
    };

    [[nodiscard]] std::vector<std::uint8_t> asBytes(const std::string &text)
    {
        return {text.begin(), text.end()};
    }

    void writeFile(const fs::path &path, const std::string &contents)
    {
        std::ofstream output(path, std::ios::binary | std::ios::trunc);
        REQUIRE(output);
        output.write(contents.data(),
                     static_cast<std::streamsize>(contents.size()));
        REQUIRE(output);
    }
} // namespace

TEST_CASE("cache publishes verified artifacts with manifests", "[cache]")
{
    TemporaryCache temporary;
    cora::cache::ContentAddressedStorage cache(temporary.root);
    const auto key = cora::crypto::SHA256::hash("cir-stage-input");
    const auto bytes = asBytes("verified CIR artifact");

    const auto published =
        cache.put(cora::cache::CacheNamespace::CIR, key, "module", ".cir",
                  bytes);
    INFO("cache write error: " << published.error);
    REQUIRE(published.published);
    REQUIRE(published.error.empty());

    const auto found =
        cache.lookup(cora::cache::CacheNamespace::CIR, key, "module", ".cir");
    REQUIRE(found.hit);
    REQUIRE(found.contentDigest == cora::crypto::SHA256::hash(
                                       bytes.data(), bytes.size()));
    REQUIRE(cache.read(found.path) == bytes);
}

TEST_CASE("cache rejects modified artifact and manifest bytes", "[cache]")
{
    TemporaryCache temporary;
    cora::cache::ContentAddressedStorage cache(temporary.root);
    const auto key = cora::crypto::SHA256::hash("cache-integrity");
    const auto published =
        cache.put(cora::cache::CacheNamespace::CIR, key, "module", ".cir",
                  asBytes("original"));
    INFO("cache write error: " << published.error);
    REQUIRE(published.published);

    writeFile(published.path, "modified");
    auto found =
        cache.lookup(cora::cache::CacheNamespace::CIR, key, "module", ".cir");
    REQUIRE_FALSE(found.hit);
    const auto repaired =
        cache.put(cora::cache::CacheNamespace::CIR, key, "module", ".cir",
                  asBytes("original"));
    REQUIRE(repaired.published);

    writeFile(cache.manifestPath(key, "module"), "invalid manifest");
    found =
        cache.lookup(cora::cache::CacheNamespace::CIR, key, "module", ".cir");
    REQUIRE_FALSE(found.hit);
    const auto repairedManifest =
        cache.put(cora::cache::CacheNamespace::CIR, key, "module", ".cir",
                  asBytes("original"));
    REQUIRE(repairedManifest.published);
    REQUIRE(cache.lookup(cora::cache::CacheNamespace::CIR, key, "module",
                         ".cir")
                .hit);
}

TEST_CASE("cache rejects different content for a verified key", "[cache]")
{
    TemporaryCache temporary;
    cora::cache::ContentAddressedStorage cache(temporary.root);
    const auto key = cora::crypto::SHA256::hash("immutable-cache-key");
    const auto first =
        cache.put(cora::cache::CacheNamespace::Object, key, "unit", ".o",
                  asBytes("first"));
    REQUIRE(first.published);

    const auto collision =
        cache.put(cora::cache::CacheNamespace::Object, key, "unit", ".o",
                  asBytes("different"));
    REQUIRE_FALSE(collision.published);
    REQUIRE(collision.error.find("cache key collision") != std::string::npos);
}

TEST_CASE("cache policy prevents writes when disabled or read-only", "[cache]")
{
    TemporaryCache temporary;
    const auto key = cora::crypto::SHA256::hash("cache-policy");
    const auto bytes = asBytes("artifact");

    cora::cache::ContentAddressedStorage readOnly(
        temporary.root, cora::cache::CachePolicy::ReadOnly);
    const auto readOnlyWrite =
        readOnly.put(cora::cache::CacheNamespace::CIR, key, "module", ".cir",
                     bytes);
    REQUIRE_FALSE(readOnlyWrite.published);
    REQUIRE(readOnlyWrite.error == "cache is read-only");

    cora::cache::ContentAddressedStorage disabled(
        temporary.root, cora::cache::CachePolicy::Disabled);
    const auto disabledLookup =
        disabled.lookup(cora::cache::CacheNamespace::CIR, key, "module",
                        ".cir");
    REQUIRE_FALSE(disabledLookup.hit);
    REQUIRE(disabledLookup.reason == "cache disabled");
}

TEST_CASE("cache labels and extensions cannot escape the cache root", "[cache]")
{
    TemporaryCache temporary;
    cora::cache::ContentAddressedStorage cache(temporary.root);
    const auto key = cora::crypto::SHA256::hash("safe-cache-path");

    const fs::path path =
        cache.pathFor(cora::cache::CacheNamespace::CIR, key, "../../outside",
                      "../../artifact.cir");
    REQUIRE(path.lexically_normal().parent_path().parent_path().parent_path() ==
            temporary.root);
}
