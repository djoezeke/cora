#include <Cora/Cache/Hash.h>
#include <Cora/Cache/HashCache.h>
#include <Cora/Support/Fsync.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "CacheTestSupport.h"

namespace
{
    /**
     * @brief Advances a file's modification time enough to defeat same-tick writes.
     */
    void bump_mtime(const std::filesystem::path &path)
    {
        std::error_code ec;
        const std::filesystem::file_time_type current =
            std::filesystem::last_write_time(path, ec);
        if (ec)
        {
            throw std::runtime_error("cannot read mtime for '" + path.string() +
                                     "': " + ec.message());
        }
        std::filesystem::last_write_time(path,
                                         current + std::chrono::seconds(2), ec);
        if (ec)
        {
            throw std::runtime_error("cannot set mtime for '" + path.string() +
                                     "': " + ec.message());
        }
    }

    /**
     * @brief Validates the fixed-size hint envelope and its embedded digest.
     */
    void check_hint(const std::filesystem::path &hint_path,
                    const cora::cache::Hash &expected,
                    std::uint64_t expected_file_size)
    {
        const std::vector<std::uint8_t> bytes =
            cora::support::read_file_bytes(hint_path);
        REQUIRE(bytes.size() == 68);

        const std::array<std::uint8_t, 4> magic{'C', 'H', 'N', 'T'};
        CHECK(std::equal(magic.begin(), magic.end(), bytes.begin()));

        const std::uint32_t version =
            static_cast<std::uint32_t>(bytes[4]) |
            (static_cast<std::uint32_t>(bytes[5]) << 8) |
            (static_cast<std::uint32_t>(bytes[6]) << 16) |
            (static_cast<std::uint32_t>(bytes[7]) << 24);
        CHECK(version == 1);

        std::uint64_t stored_size = 0;
        for (int index = 0; index < 8; ++index)
        {
            stored_size |= static_cast<std::uint64_t>(bytes[28 + index])
                           << (index * 8);
        }
        CHECK(stored_size == expected_file_size);
        CHECK(std::equal(expected.bytes.begin(), expected.bytes.end(),
                         bytes.begin() + 36));
    }

    /**
     * @brief Enables hook recording for a test and restores it afterwards.
     */
    class HookRecording
    {
    public:
        HookRecording()
        {
            cora::support::set_fsync_hook_recording(true);
            cora::support::reset_fsync_hook_stats();
        }

        ~HookRecording()
        {
            cora::support::set_fsync_hook_recording(false);
        }

        HookRecording(const HookRecording &) = delete;
        HookRecording &operator=(const HookRecording &) = delete;
        HookRecording(HookRecording &&) = delete;
        HookRecording &operator=(HookRecording &&) = delete;
    };
} // namespace

TEST_CASE("HashCache returns stable content hashes", "[cache][hashcache]")
{
    cora::test::TempDir directory;
    const std::filesystem::path file = directory / "source.cora";
    const std::string content = "func main() {}\n";
    cora::test::write_text(file, content);

    cora::cache::HashCache cache(directory / "cache");
    const cora::cache::Hash expected =
        cora::cache::hash_bytes(std::string_view(content));

    CHECK(cache.content_hash(file) == expected);
    CHECK(cache.content_hash(file) == expected);
    CHECK(cache.try_content_hash(file) == expected);

    const std::filesystem::path hint = cache.hint_path_for(file);
    CHECK(std::filesystem::is_regular_file(hint));
    CHECK(hint.parent_path().filename() == "h");
    CHECK(hint.extension() == ".hint");
    check_hint(hint, expected, static_cast<std::uint64_t>(content.size()));
}

TEST_CASE("HashCache hint writes are durable and reused", "[cache][hashcache]")
{
    cora::test::TempDir directory;
    const std::filesystem::path file = directory / "source.cora";
    const std::string content = "durable hint\n";
    cora::test::write_text(file, content);

    std::error_code ec;
    std::filesystem::create_directories(directory / "cache/h", ec);
    REQUIRE_FALSE(ec);
    std::filesystem::create_directories(directory / "cache/t", ec);
    REQUIRE_FALSE(ec);

    cora::cache::HashCache cache(directory / "cache");
    const cora::cache::Hash expected =
        cora::cache::hash_bytes(std::string_view(content));

    cora::support::FsyncHookStats stats;
    {
        HookRecording recording;
        CHECK(cache.content_hash(file) == expected);
        stats = cora::support::get_fsync_hook_stats();
    }

    CHECK(stats.file_sync_calls >= 1);
    CHECK(stats.rename_calls >= 1);
    CHECK(stats.fsync_dir_calls >= 1);

    const auto file_sync_event =
        std::find(stats.events.begin(), stats.events.end(), "file_sync");
    const auto rename_event =
        std::find(stats.events.begin(), stats.events.end(), "rename");
    const auto directory_event =
        std::find(stats.events.begin(), stats.events.end(), "fsync_dir");
    REQUIRE(file_sync_event != stats.events.end());
    REQUIRE(rename_event != stats.events.end());
    REQUIRE(directory_event != stats.events.end());
    CHECK(file_sync_event < rename_event);
    CHECK(rename_event < directory_event);

    {
        HookRecording recording;
        cora::cache::HashCache fresh(directory / "cache");
        CHECK(fresh.content_hash(file) == expected);
        stats = cora::support::get_fsync_hook_stats();
    }

    CHECK(stats.file_sync_calls == 0);
    CHECK(stats.rename_calls == 0);
    CHECK(stats.fsync_dir_calls == 0);
}

TEST_CASE("HashCache invalidates on metadata mismatch", "[cache][hashcache]")
{
    cora::test::TempDir directory;
    const std::filesystem::path file = directory / "source.cora";
    cora::test::write_text(file, "aaaa");

    cora::cache::HashCache cache(directory / "cache");
    const cora::cache::Hash original = cache.content_hash(file);

    cora::test::write_text(file, "bbbb");
    bump_mtime(file);
    const cora::cache::Hash same_size = cache.content_hash(file);
    CHECK(same_size == cora::cache::hash_bytes("bbbb"));
    CHECK(same_size != original);

    cora::test::write_text(file, "cccccc");
    const cora::cache::Hash larger = cache.content_hash(file);
    CHECK(larger == cora::cache::hash_bytes("cccccc"));

    cora::test::write_text(file, "aaaa");
    bump_mtime(file);
    CHECK(cache.content_hash(file) == original);

    cora::cache::HashCache fresh(directory / "cache");
    CHECK(fresh.content_hash(file) == original);
}

TEST_CASE("HashCache ignores missing and corrupt hints", "[cache][hashcache]")
{
    cora::test::TempDir directory;
    const std::filesystem::path file = directory / "source.cora";
    cora::test::write_text(file, "content");

    cora::cache::HashCache cache(directory / "cache");
    const cora::cache::Hash expected = cache.content_hash(file);
    const std::filesystem::path hint = cache.hint_path_for(file);
    REQUIRE(std::filesystem::is_regular_file(hint));

    std::error_code ec;
    std::filesystem::remove(hint, ec);
    REQUIRE_FALSE(ec);
    cora::cache::HashCache after_removal(directory / "cache");
    CHECK(after_removal.content_hash(file) == expected);
    REQUIRE(std::filesystem::is_regular_file(hint));

    cora::test::write_text(hint, "corrupt");
    cora::cache::HashCache after_corruption(directory / "cache");
    CHECK(after_corruption.content_hash(file) == expected);
    check_hint(hint, expected, 7);
}

TEST_CASE("HashCache reports missing and non-regular paths", "[cache][hashcache]")
{
    cora::test::TempDir directory;
    cora::cache::HashCache cache(directory / "cache");

    CHECK_FALSE(cache.try_content_hash(directory / "missing.cora"));
    CHECK_THROWS_AS(cache.content_hash(directory / "missing.cora"),
                    cora::support::CacheError);

    CHECK_FALSE(cache.try_content_hash(directory.path()));
    CHECK_THROWS_AS(cache.content_hash(directory.path()),
                    cora::support::CacheError);
}

TEST_CASE("HashCache handles empty files", "[cache][hashcache]")
{
    cora::test::TempDir directory;
    const std::filesystem::path file = directory / "empty.cora";
    cora::test::write_text(file, std::string_view{});

    cora::cache::HashCache cache(directory / "cache");
    const cora::cache::Hash expected = cora::cache::hash_bytes(std::string_view{});
    CHECK(cache.content_hash(file) == expected);
    check_hint(cache.hint_path_for(file), expected, 0);
}

TEST_CASE("HashCache concurrent hint writes remain consistent",
          "[cache][hashcache][concurrency]")
{
    cora::test::TempDir directory;
    const std::filesystem::path file = directory / "shared.cora";
    const std::string content(4096, 'z');
    cora::test::write_text(file, content);

    cora::cache::HashCache cache(directory / "cache");
    const cora::cache::Hash expected =
        cora::cache::hash_bytes(std::string_view(content));

    std::atomic<bool> failed{false};
    std::vector<std::thread> threads;
    for (int worker = 0; worker < 8; ++worker)
    {
        threads.emplace_back(
            [&cache, &file, &expected, &failed]()
            {
                try
                {
                    for (int iteration = 0; iteration < 8; ++iteration)
                    {
                        if (cache.content_hash(file) != expected)
                        {
                            failed.store(true, std::memory_order_relaxed);
                        }
                    }
                }
                catch (...)
                {
                    failed.store(true, std::memory_order_relaxed);
                }
            });
    }
    for (std::thread &thread : threads)
    {
        thread.join();
    }
    CHECK_FALSE(failed.load(std::memory_order_relaxed));

    cache.clear_memory_cache();
    cora::cache::HashCache fresh(directory / "cache");
    CHECK(fresh.content_hash(file) == expected);
    check_hint(cache.hint_path_for(file), expected, 4096);
}
