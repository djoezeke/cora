#include <Cora/Support/Fsync.h>

#include <atomic>
#include <cerrno>
#include <cstring>
#include <mutex>
#include <string>
#include <system_error>
#include <thread>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

namespace cora::support
{
    namespace
    {
        std::atomic<bool> g_record_events{false};
        std::atomic<std::uint64_t> g_file_sync_calls{0};
        std::atomic<std::uint64_t> g_rename_calls{0};
        std::atomic<std::uint64_t> g_fsync_dir_calls{0};
        std::atomic<std::uint32_t> g_last_win_flags{0};
        std::mutex g_events_mutex;
        std::vector<std::string> g_events;

        void record_event(const char *name)
        {
            if (!g_record_events.load(std::memory_order_relaxed))
            {
                return;
            }
            std::lock_guard<std::mutex> lock(g_events_mutex);
            if (g_events.size() < 4096)
            {
                g_events.emplace_back(name);
            }
        }

#ifdef _WIN32
        std::string format_win_error(DWORD err)
        {
            return "win32 error " + std::to_string(err);
        }
#endif
    } // namespace

    void set_fsync_hook_recording(bool enabled)
    {
        g_record_events.store(enabled, std::memory_order_release);
    }

    void reset_fsync_hook_stats()
    {
        g_file_sync_calls.store(0, std::memory_order_relaxed);
        g_rename_calls.store(0, std::memory_order_relaxed);
        g_fsync_dir_calls.store(0, std::memory_order_relaxed);
        g_last_win_flags.store(0, std::memory_order_relaxed);
        std::lock_guard<std::mutex> lock(g_events_mutex);
        g_events.clear();
    }

    FsyncHookStats get_fsync_hook_stats()
    {
        FsyncHookStats stats;
        stats.file_sync_calls = g_file_sync_calls.load(std::memory_order_relaxed);
        stats.rename_calls = g_rename_calls.load(std::memory_order_relaxed);
        stats.fsync_dir_calls = g_fsync_dir_calls.load(std::memory_order_relaxed);
        stats.last_windows_move_flags = g_last_win_flags.load(std::memory_order_relaxed);
        std::lock_guard<std::mutex> lock(g_events_mutex);
        stats.events = g_events;
        return stats;
    }

    void fsync_dir(const std::filesystem::path &dir)
    {
        g_fsync_dir_calls.fetch_add(1, std::memory_order_relaxed);
        record_event("fsync_dir");

#ifdef _WIN32
        (void)dir;
#else
        if (dir.empty())
        {
            return;
        }
        int flags = O_RDONLY;
#ifdef O_DIRECTORY
        flags |= O_DIRECTORY;
#endif
        const int fd = ::open(dir.c_str(), flags);
        if (fd < 0)
        {
            throw CacheError("fsync_dir: failed to open directory '" +
                             dir.string() + "': " + std::strerror(errno));
        }
        int res = 0;
        do
        {
            res = ::fsync(fd);
        } while (res < 0 && errno == EINTR);
        const int saved_errno = errno;
        ::close(fd);
        if (res < 0 && saved_errno != EINVAL)
        {
            throw CacheError("fsync_dir: fsync failed for '" + dir.string() +
                             "': " + std::strerror(saved_errno));
        }
#endif
    }

    void write_file_durable(const std::filesystem::path &path,
                            std::span<const std::uint8_t> data)
    {
        std::error_code ec;
        if (!path.parent_path().empty())
        {
            std::filesystem::create_directories(path.parent_path(), ec);
            if (ec)
            {
                throw CacheError("failed to create directory '" +
                                 path.parent_path().string() + "': " +
                                 ec.message());
            }
        }

#ifdef _WIN32
        const std::wstring wpath = path.wstring();
        HANDLE handle = CreateFileW(
            wpath.c_str(), GENERIC_WRITE,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
            CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (handle == INVALID_HANDLE_VALUE)
        {
            throw CacheError("failed to open file for durable write '" +
                             path.string() + "': " +
                             format_win_error(GetLastError()));
        }

        std::size_t offset = 0;
        while (offset < data.size())
        {
            const DWORD chunk = static_cast<DWORD>(
                std::min<std::size_t>(data.size() - offset, 0x40000000ULL));
            DWORD written = 0;
            if (!WriteFile(handle, data.data() + offset, chunk, &written, nullptr))
            {
                const DWORD err = GetLastError();
                CloseHandle(handle);
                throw CacheError("failed to write file '" + path.string() +
                                 "': " + format_win_error(err));
            }
            if (written == 0)
            {
                CloseHandle(handle);
                throw CacheError("short write on file '" + path.string() + "'");
            }
            offset += written;
        }

        if (!FlushFileBuffers(handle))
        {
            const DWORD err = GetLastError();
            CloseHandle(handle);
            throw CacheError("FlushFileBuffers failed for '" + path.string() +
                             "': " + format_win_error(err));
        }
        CloseHandle(handle);
        g_file_sync_calls.fetch_add(1, std::memory_order_relaxed);
        record_event("file_sync");
#else
        const int fd = ::open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fd < 0)
        {
            throw CacheError("failed to open file for durable write '" +
                             path.string() + "': " + std::strerror(errno));
        }
        std::size_t offset = 0;
        while (offset < data.size())
        {
            const ssize_t n =
                ::write(fd, data.data() + offset, data.size() - offset);
            if (n < 0)
            {
                if (errno == EINTR)
                {
                    continue;
                }
                const int err = errno;
                ::close(fd);
                throw CacheError("failed to write file '" + path.string() +
                                 "': " + std::strerror(err));
            }
            offset += static_cast<std::size_t>(n);
        }

        int sync_res = 0;
        do
        {
            sync_res = ::fsync(fd);
        } while (sync_res < 0 && errno == EINTR);
        const int sync_err = errno;
        ::close(fd);
        if (sync_res < 0)
        {
            throw CacheError("fsync failed for '" + path.string() +
                             "': " + std::strerror(sync_err));
        }
        g_file_sync_calls.fetch_add(1, std::memory_order_relaxed);
        record_event("file_sync");
#endif
    }

    void durable_rename(const std::filesystem::path &staged,
                        const std::filesystem::path &final_path)
    {
        const std::filesystem::path parent = final_path.parent_path();
        bool created_parent = false;
        if (!parent.empty())
        {
            std::error_code ec;
            if (!std::filesystem::exists(parent, ec))
            {
                created_parent = std::filesystem::create_directories(parent, ec);
                if (ec)
                {
                    throw CacheError("failed to create destination directory '" +
                                     parent.string() + "': " + ec.message());
                }
            }
        }
        if (created_parent && !parent.parent_path().empty())
        {
            fsync_dir(parent.parent_path());
        }

#ifdef _WIN32
        const std::wstring wsrc = staged.wstring();
        const std::wstring wdst = final_path.wstring();
        const DWORD flags = MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH;
        g_last_win_flags.store(flags, std::memory_order_relaxed);

        DWORD last_err = 0;
        bool moved = false;
        for (int attempt = 0; attempt < 8; ++attempt)
        {
            if (MoveFileExW(wsrc.c_str(), wdst.c_str(), flags))
            {
                moved = true;
                break;
            }
            last_err = GetLastError();
            if (last_err != ERROR_ACCESS_DENIED &&
                last_err != ERROR_SHARING_VIOLATION)
            {
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        if (!moved)
        {
            throw CacheError("MoveFileExW failed moving '" + staged.string() +
                             "' to '" + final_path.string() +
                             "': " + format_win_error(last_err));
        }
        g_rename_calls.fetch_add(1, std::memory_order_relaxed);
        record_event("rename");
#else
        if (::rename(staged.c_str(), final_path.c_str()) != 0)
        {
            throw CacheError("rename failed moving '" + staged.string() +
                             "' to '" + final_path.string() +
                             "': " + std::strerror(errno));
        }
        g_rename_calls.fetch_add(1, std::memory_order_relaxed);
        record_event("rename");
#endif
        fsync_dir(parent);
    }

    std::vector<std::uint8_t> read_file_bytes(const std::filesystem::path &path)
    {
#ifdef _WIN32
        const std::wstring wpath = path.wstring();
        HANDLE handle = CreateFileW(
            wpath.c_str(), GENERIC_READ,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
            OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (handle == INVALID_HANDLE_VALUE)
        {
            throw CacheError("failed to open file '" + path.string() +
                             "': " + format_win_error(GetLastError()));
        }
        LARGE_INTEGER size{};
        if (!GetFileSizeEx(handle, &size) || size.QuadPart < 0)
        {
            const DWORD err = GetLastError();
            CloseHandle(handle);
            throw CacheError("failed to query size of '" + path.string() +
                             "': " + format_win_error(err));
        }
        std::vector<std::uint8_t> out(static_cast<std::size_t>(size.QuadPart));
        std::size_t offset = 0;
        while (offset < out.size())
        {
            const DWORD chunk = static_cast<DWORD>(
                std::min<std::size_t>(out.size() - offset, 0x40000000ULL));
            DWORD read_bytes = 0;
            if (!ReadFile(handle, out.data() + offset, chunk, &read_bytes, nullptr))
            {
                const DWORD err = GetLastError();
                CloseHandle(handle);
                throw CacheError("failed to read file '" + path.string() +
                                 "': " + format_win_error(err));
            }
            if (read_bytes == 0)
            {
                break;
            }
            offset += read_bytes;
        }
        CloseHandle(handle);
        out.resize(offset);
        return out;
#else
        const int fd = ::open(path.c_str(), O_RDONLY);
        if (fd < 0)
        {
            throw CacheError("failed to open file '" + path.string() +
                             "': " + std::strerror(errno));
        }
        std::vector<std::uint8_t> out;
        std::uint8_t buf[65536];
        for (;;)
        {
            const ssize_t n = ::read(fd, buf, sizeof(buf));
            if (n < 0)
            {
                if (errno == EINTR)
                {
                    continue;
                }
                const int err = errno;
                ::close(fd);
                throw CacheError("failed to read file '" + path.string() +
                                 "': " + std::strerror(err));
            }
            if (n == 0)
            {
                break;
            }
            out.insert(out.end(), buf, buf + n);
        }
        ::close(fd);
        return out;
#endif
    }
} // namespace cora::support
