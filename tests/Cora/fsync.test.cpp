#include <Cora/Support/Fsync.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "CacheTestSupport.h"

namespace
{
    /**
     * @brief Returns a byte view over a string.
     */
    std::span<const std::uint8_t> bytes_of(std::string_view text)
    {
        return std::span<const std::uint8_t>(
            reinterpret_cast<const std::uint8_t *>(text.data()), text.size());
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

    /**
     * @brief Returns true when `name` appears in the hook event log.
     */
    bool has_event(const cora::support::FsyncHookStats &stats,
                   std::string_view name)
    {
        return std::find(stats.events.begin(), stats.events.end(), name) !=
               stats.events.end();
    }
} // namespace

TEST_CASE("write_file_durable creates and syncs files", "[cache][fsync]")
{
    cora::test::TempDir directory;
    HookRecording recording;

    const std::string content = "durable-data";
    const std::filesystem::path file = directory / "nested/dir/data.bin";
    cora::support::write_file_durable(file, bytes_of(content));

    CHECK(cora::test::read_text(file) == content);
    const cora::support::FsyncHookStats stats =
        cora::support::get_fsync_hook_stats();
    CHECK(stats.file_sync_calls >= 1);
    CHECK(has_event(stats, "file_sync"));

    const std::filesystem::path empty = directory / "empty.bin";
    cora::support::write_file_durable(empty,
                                      std::span<const std::uint8_t>{});
    CHECK(std::filesystem::file_size(empty) == 0);
}

TEST_CASE("durable_rename commits atomically and syncs the directory",
          "[cache][fsync]")
{
    cora::test::TempDir directory;
    const std::filesystem::path staged = directory / "t/item.tmp";
    const std::filesystem::path final_path = directory / "final.bin";
    cora::test::write_text(staged, "payload");
    cora::test::write_text(final_path, "old-payload");

    HookRecording recording;
    cora::support::durable_rename(staged, final_path);

    CHECK_FALSE(std::filesystem::exists(staged));
    CHECK(cora::test::read_text(final_path) == "payload");

    const cora::support::FsyncHookStats stats =
        cora::support::get_fsync_hook_stats();
    CHECK(stats.rename_calls >= 1);
    CHECK(stats.fsync_dir_calls >= 1);
    CHECK(has_event(stats, "rename"));
    CHECK(has_event(stats, "fsync_dir"));

    const auto rename_event =
        std::find(stats.events.begin(), stats.events.end(), "rename");
    const auto directory_event =
        std::find(stats.events.begin(), stats.events.end(), "fsync_dir");
    REQUIRE(rename_event != stats.events.end());
    REQUIRE(directory_event != stats.events.end());
    CHECK(rename_event < directory_event);

#ifdef _WIN32
    CHECK(stats.last_windows_move_flags == (0x1U | 0x8U));
#else
    CHECK(stats.last_windows_move_flags == 0);
#endif
}

TEST_CASE("fsync helpers flush files and directories", "[cache][fsync]")
{
    cora::test::TempDir directory;
    const std::filesystem::path file = directory / "file.bin";
    cora::test::write_text(file, "flush");

    HookRecording recording;
    cora::support::fsync_dir(directory.path());
    cora::support::FsyncHookStats stats =
        cora::support::get_fsync_hook_stats();
    CHECK(stats.fsync_dir_calls >= 1);
    CHECK(has_event(stats, "fsync_dir"));

    cora::support::reset_fsync_hook_stats();
    cora::support::fsync_file(file);
    stats = cora::support::get_fsync_hook_stats();
    CHECK(stats.file_sync_calls >= 1);
    CHECK(has_event(stats, "file_sync"));

    CHECK_THROWS_AS(cora::support::fsync_file(directory / "missing.bin"),
                    cora::support::CacheError);
    CHECK_THROWS_AS(cora::support::fsync_file(directory.path()),
                    cora::support::CacheError);
#ifndef _WIN32
    CHECK_THROWS_AS(cora::support::fsync_dir(directory / "missing"),
                    cora::support::CacheError);
    CHECK_THROWS_AS(cora::support::fsync_dir(std::filesystem::path{}),
                    cora::support::CacheError);
#endif
}

TEST_CASE("read_file_bytes reports read errors", "[cache][fsync]")
{
    cora::test::TempDir directory;
    const std::filesystem::path file = directory / "data.bin";
    const std::string content = "abcdef";
    cora::test::write_text(file, content);

    const std::vector<std::uint8_t> bytes =
        cora::support::read_file_bytes(file);
    REQUIRE(bytes.size() == content.size());
    CHECK(std::equal(bytes.begin(), bytes.end(), bytes_of(content).begin()));

    CHECK_THROWS_AS(cora::support::read_file_bytes(directory / "missing.bin"),
                    cora::support::CacheError);
    CHECK_THROWS_AS(cora::support::read_file_bytes(directory.path()),
                    cora::support::CacheError);
}

TEST_CASE("read_file_chunks streams bounded chunks", "[cache][fsync]")
{
    cora::test::TempDir directory;
    const std::filesystem::path file = directory / "large.bin";
    const std::string content(200000, 'q');
    cora::test::write_text(file, content);

    std::size_t total = 0;
    std::size_t chunks = 0;
    cora::support::read_file_chunks(
        file,
        [&total, &chunks](std::span<const std::uint8_t> chunk)
        {
            CHECK(chunk.size() <= 65536);
            total += chunk.size();
            ++chunks;
        });
    CHECK(total == content.size());
    CHECK(chunks > 1);

    cora::support::read_file_chunks(
        file, [](std::span<const std::uint8_t>) {});
}

TEST_CASE("durable writes report directory failures", "[cache][fsync]")
{
    cora::test::TempDir directory;
    const std::filesystem::path blocker = directory / "blocker";
    cora::test::write_text(blocker, "not a directory");

    CHECK_THROWS_AS(
        cora::support::write_file_durable(blocker / "child", bytes_of("x")),
        cora::support::CacheError);

    CHECK_THROWS_AS(
        cora::support::durable_rename(directory / "missing.tmp",
                                      directory / "final.bin"),
        cora::support::CacheError);
}
