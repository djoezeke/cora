/**
 * @file SourceManager.cpp
 * @brief Implements file registration, path normalization, lazy line tables,
 *        content updates, and thread-safe lookups.
 *
 * All public mutators take the manager mutex and delegate to `_unlocked`
 * helpers. Reads also lock because `get_file` returns a borrowed pointer whose
 * content may be replaced concurrently.
 */

#include <Cora/Support/SourceManager.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <utility>

namespace cora::core
{
    namespace
    {
        /**
         * @brief Reads a whole binary file.
         *
         * @param[in] path Filesystem path.
         * @return File contents, or an empty string when opening or reading
         *         fails.
         */
        [[nodiscard]] std::string read_file_impl(const std::string &path)
        {
            std::ifstream input(path, std::ios::binary);
            if (!input)
            {
                return {};
            }
            std::string content{std::istreambuf_iterator<char>(input),
                                std::istreambuf_iterator<char>()};
            if (input.bad())
            {
                return {};
            }
            return content;
        }
    } // namespace

    // =======================================================================
    // SourceFile
    // =======================================================================
    SourceFile::SourceFile(FileID id, std::string path, std::string content,
                           bool virtual_file)
        : id_(id), path_(std::move(path)), content_(std::move(content)),
          virtual_(virtual_file)
    {
        rebuild_line_table();
    }

    void SourceFile::rebuild_line_table()
    {
        line_starts_.clear();
        line_starts_.push_back(0);
        for (std::size_t index = 0; index < content_.size(); ++index)
        {
            if (content_[index] == '\n' && index + 1 < content_.size())
            {
                line_starts_.push_back(static_cast<std::uint32_t>(index + 1));
            }
        }
    }

    std::uint32_t SourceFile::line_of(std::uint32_t offset) const
    {
        if (line_starts_.empty())
        {
            return 1;
        }
        const auto found = std::upper_bound(line_starts_.begin(),
                                            line_starts_.end(), offset);
        return static_cast<std::uint32_t>(
            std::max<std::ptrdiff_t>(1, found - line_starts_.begin()));
    }

    std::uint32_t SourceFile::column_of(std::uint32_t offset) const
    {
        const std::uint32_t line = line_of(offset);
        const std::uint32_t start = line_start(line);
        return offset >= start ? offset - start + 1 : 1;
    }

    std::uint32_t SourceFile::line_start(std::uint32_t line) const
    {
        if (line_starts_.empty() || line == 0)
        {
            return 0;
        }
        const std::size_t index = line - 1;
        if (index >= line_starts_.size())
        {
            return static_cast<std::uint32_t>(content_.size());
        }
        return line_starts_[index];
    }

    std::string_view SourceFile::line_text(std::uint32_t line) const
    {
        if (line_starts_.empty() || line == 0)
        {
            return {};
        }
        const std::size_t index = line - 1;
        if (index >= line_starts_.size())
        {
            return {};
        }
        const std::size_t start = line_starts_[index];
        std::size_t end = index + 1 < line_starts_.size()
                              ? line_starts_[index + 1]
                              : content_.size();
        while (end > start &&
               (content_[end - 1] == '\n' || content_[end - 1] == '\r'))
        {
            --end;
        }
        return std::string_view(content_).substr(start, end - start);
    }

    SourceSpan SourceFile::span(std::uint32_t start,
                                std::uint32_t end) const noexcept
    {
        const std::uint32_t limit = static_cast<std::uint32_t>(content_.size());
        return SourceSpan{id_, std::min(start, limit), std::min(end, limit)};
    }

    void SourceFile::update(std::string content)
    {
        content_ = std::move(content);
        ++revision_;
        rebuild_line_table();
    }

    // =======================================================================
    // SourceManager
    // =======================================================================
    std::string SourceManager::normalize_path(std::string_view path)
    {
        return normalize_path_unlocked(path);
    }

    std::string SourceManager::normalize_path_unlocked(std::string_view path)
    {
        if (path.empty())
        {
            return {};
        }
        std::string text(path);
        std::replace(text.begin(), text.end(), '\\', '/');
        try
        {
            return std::filesystem::path(text)
                .lexically_normal()
                .generic_string();
        }
        catch (...)
        {
            return text;
        }
    }

    FileID SourceManager::add_virtual_file(std::string path,
                                           std::string content, bool replace)
    {
        const std::string normalized = normalize_path(path);
        std::lock_guard<std::mutex> lock(mutex_);
        const auto found = paths_.find(normalized);
        if (found != paths_.end())
        {
            SourceFile *existing = get_file_unlocked(found->second);
            if (existing != nullptr && replace)
            {
                existing->update(std::move(content));
            }
            return found->second;
        }

        const FileID id = next_id_++;
        auto file = std::make_unique<SourceFile>(id, normalized,
                                                 std::move(content), true);
        files_.push_back(std::move(file));
        paths_.emplace(normalized, id);
        return id;
    }

    FileID SourceManager::add_file(std::string path, bool replace)
    {
        const std::string normalized = normalize_path(path);
        {
            std::lock_guard<std::mutex> lock(mutex_);
            const auto found = paths_.find(normalized);
            if (found != paths_.end())
            {
                if (!replace)
                {
                    return found->second;
                }
            }
        }

        std::optional<std::string> content = read_file(normalized);
        if (!content)
        {
            return INVALID_FILE_ID;
        }
        return add_virtual_file(normalized, std::move(*content), replace);
    }

    std::optional<std::string>
    SourceManager::read_file(const std::string &path)
    {
        std::string content = read_file_impl(path);
        if (content.empty())
        {
            std::ifstream check(path, std::ios::binary);
            if (!check)
            {
                return std::nullopt;
            }
        }
        return content;
    }

    std::optional<FileID>
    SourceManager::get_file_id(std::string_view path) const
    {
        const std::string normalized = normalize_path(path);
        std::lock_guard<std::mutex> lock(mutex_);
        const auto found = paths_.find(normalized);
        if (found == paths_.end())
        {
            return std::nullopt;
        }
        return found->second;
    }

    SourceFile *SourceManager::get_file_unlocked(FileID id) const
    {
        if (id == INVALID_FILE_ID || id > files_.size())
        {
            return nullptr;
        }
        return files_[id - 1].get();
    }

    const SourceFile *SourceManager::get_file(FileID id) const
    {
        std::lock_guard<std::mutex> lock(mutex_);
        return get_file_unlocked(id);
    }

    const std::string *SourceManager::get_source(FileID id) const
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const SourceFile *file = get_file_unlocked(id);
        return file == nullptr ? nullptr : &file->content();
    }

    std::string_view SourceManager::get_source_view(FileID id) const
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const SourceFile *file = get_file_unlocked(id);
        return file == nullptr ? std::string_view{} : file->content_view();
    }

    std::string_view SourceManager::get_path(FileID id) const
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const SourceFile *file = get_file_unlocked(id);
        return file == nullptr ? std::string_view{} : file->path_view();
    }

    std::optional<SourceSpan>
    SourceManager::get_span(FileID id, std::uint32_t start,
                            std::uint32_t end) const
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const SourceFile *file = get_file_unlocked(id);
        if (file == nullptr)
        {
            return std::nullopt;
        }
        return file->span(start, end);
    }

    std::vector<FileID> SourceManager::files() const
    {
        std::lock_guard<std::mutex> lock(mutex_);
        std::vector<FileID> result;
        result.reserve(files_.size());
        for (const auto &file : files_)
        {
            if (file != nullptr)
            {
                result.push_back(file->id());
            }
        }
        return result;
    }

    std::size_t SourceManager::size() const
    {
        std::lock_guard<std::mutex> lock(mutex_);
        return files_.size();
    }

    bool SourceManager::update_file(FileID id, std::string content)
    {
        std::lock_guard<std::mutex> lock(mutex_);
        SourceFile *file = get_file_unlocked(id);
        if (file == nullptr)
        {
            return false;
        }
        file->update(std::move(content));
        return true;
    }

    bool SourceManager::remove_file(FileID id)
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (id == INVALID_FILE_ID || id > files_.size())
        {
            return false;
        }
        auto &slot = files_[id - 1];
        if (slot == nullptr)
        {
            return false;
        }
        paths_.erase(slot->path());
        slot.reset();
        return true;
    }

    void SourceManager::clear()
    {
        std::lock_guard<std::mutex> lock(mutex_);
        files_.clear();
        paths_.clear();
        next_id_ = 1;
    }

} // namespace cora::core
