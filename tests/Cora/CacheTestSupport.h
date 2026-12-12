#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>

namespace cora::test
{
    /**
     * @brief Creates a unique temporary directory and removes it on scope exit.
     */
    class TempDir
    {
    public:
        TempDir()
        {
            static std::atomic<std::uint64_t> sequence{0};
            const auto stamp =
                std::chrono::steady_clock::now().time_since_epoch().count();
            const auto seq = sequence.fetch_add(1, std::memory_order_relaxed);
            path_ = std::filesystem::temp_directory_path() /
                    ("cora-cache-test-" + std::to_string(stamp) + "-" +
                     std::to_string(seq));

            std::error_code ec;
            std::filesystem::create_directories(path_, ec);
            if (ec)
            {
                throw std::runtime_error("cannot create temporary directory '" +
                                         path_.string() + "': " + ec.message());
            }
        }

        ~TempDir()
        {
            std::error_code ec;
            std::filesystem::remove_all(path_, ec);
        }

        TempDir(const TempDir &) = delete;
        TempDir &operator=(const TempDir &) = delete;
        TempDir(TempDir &&) = delete;
        TempDir &operator=(TempDir &&) = delete;

        [[nodiscard]] const std::filesystem::path &path() const noexcept
        {
            return path_;
        }

        [[nodiscard]] std::filesystem::path
        operator/(std::string_view name) const
        {
            return path_ / std::string(name);
        }

    private:
        std::filesystem::path path_;
    };

    /**
     * @brief Writes `text` to `path`, creating parent directories as needed.
     */
    inline void write_text(const std::filesystem::path &path,
                           std::string_view text)
    {
        if (!path.parent_path().empty())
        {
            std::error_code ec;
            std::filesystem::create_directories(path.parent_path(), ec);
            if (ec)
            {
                throw std::runtime_error("cannot create directory '" +
                                         path.parent_path().string() + "': " +
                                         ec.message());
            }
        }

        std::ofstream output(path, std::ios::binary | std::ios::trunc);
        if (!output)
        {
            throw std::runtime_error("cannot open file for writing: " +
                                     path.string());
        }
        output.write(text.data(), static_cast<std::streamsize>(text.size()));
        if (!output)
        {
            throw std::runtime_error("cannot write file: " + path.string());
        }
    }

    /**
     * @brief Reads a whole file as binary text.
     */
    inline std::string read_text(const std::filesystem::path &path)
    {
        std::ifstream input(path, std::ios::binary);
        if (!input)
        {
            throw std::runtime_error("cannot open file for reading: " +
                                     path.string());
        }
        return std::string(std::istreambuf_iterator<char>(input),
                           std::istreambuf_iterator<char>());
    }
} // namespace cora::test
