#ifndef CORA_SUPPORT_SOURCEMANAGER_H
#define CORA_SUPPORT_SOURCEMANAGER_H

#include <Cora/Support/SourceLocation.h>

#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace cora::core
{

    // -----------------------------------------------------------------------
    // SourceFile
    //
    // Immutable-ish source buffer plus a lazily maintained line table. A
    // SourceFile is owned by the SourceManager and remains address-stable even
    // when other files are added, which lets units and diagnostics borrow it.
    // -----------------------------------------------------------------------
    class SourceFile
    {
    public:
        SourceFile(FileID id, std::string path, std::string content,
                   bool virtual_file = false);

        [[nodiscard]] FileID id() const noexcept { return id_; }
        [[nodiscard]] const std::string &path() const noexcept { return path_; }
        [[nodiscard]] std::string_view path_view() const noexcept
        {
            return path_;
        }
        [[nodiscard]] const std::string &content() const noexcept
        {
            return content_;
        }
        [[nodiscard]] std::string_view content_view() const noexcept
        {
            return content_;
        }
        // Compatibility with the original SourceManager API.
        [[nodiscard]] const std::string &GetContent() const noexcept
        {
            return content_;
        }
        [[nodiscard]] bool is_virtual() const noexcept { return virtual_; }
        [[nodiscard]] std::uint64_t revision() const noexcept
        {
            return revision_;
        }
        [[nodiscard]] std::uint32_t size() const noexcept
        {
            return static_cast<std::uint32_t>(content_.size());
        }

        [[nodiscard]] std::uint32_t line_of(std::uint32_t offset) const;
        [[nodiscard]] std::uint32_t column_of(std::uint32_t offset) const;
        [[nodiscard]] std::uint32_t line_start(std::uint32_t line) const;
        [[nodiscard]] std::string_view line_text(std::uint32_t line) const;
        [[nodiscard]] SourceSpan span(std::uint32_t start,
                                      std::uint32_t end) const noexcept;

        void update(std::string content);

    private:
        void rebuild_line_table();

        FileID id_ = INVALID_FILE_ID;
        std::string path_;
        std::string content_;
        bool virtual_ = false;
        std::uint64_t revision_ = 1;
        std::vector<std::uint32_t> line_starts_;
    };

    // -----------------------------------------------------------------------
    // SourceManager
    //
    // Owns every source buffer in a compilation session. File IDs are stable
    // for the lifetime of the manager, paths are normalized, and all mutating
    // operations are serialized so parallel jobs can safely request files.
    // -----------------------------------------------------------------------
    class SourceManager
    {
    public:
        SourceManager() = default;
        SourceManager(const SourceManager &) = delete;
        SourceManager &operator=(const SourceManager &) = delete;

        /// Register an in-memory buffer. If the path already exists, the
        /// existing file is returned unless `replace` is true.
        FileID add_virtual_file(std::string path, std::string content,
                                bool replace = false);

        /// Load a file from disk. Returns INVALID_FILE_ID on failure.
        FileID add_file(std::string path, bool replace = false);

        /// Read a file from disk without registering it.
        [[nodiscard]] static std::optional<std::string>
        read_file(const std::string &path);

        [[nodiscard]] std::optional<FileID>
        get_file_id(std::string_view path) const;
        [[nodiscard]] const SourceFile *get_file(FileID id) const;
        [[nodiscard]] const std::string *get_source(FileID id) const;
        [[nodiscard]] std::string_view get_source_view(FileID id) const;
        [[nodiscard]] std::string_view get_path(FileID id) const;

        [[nodiscard]] std::optional<SourceSpan>
        get_span(FileID id, std::uint32_t start, std::uint32_t end) const;

        [[nodiscard]] std::vector<FileID> files() const;
        [[nodiscard]] std::size_t size() const;

        bool update_file(FileID id, std::string content);
        bool remove_file(FileID id);
        void clear();

        [[nodiscard]] static std::string normalize_path(std::string_view path);

    private:
        [[nodiscard]] static std::string normalize_path_unlocked(
            std::string_view path);
        [[nodiscard]] SourceFile *get_file_unlocked(FileID id) const;

        mutable std::mutex mutex_;
        std::vector<std::unique_ptr<SourceFile>> files_;
        std::unordered_map<std::string, FileID> paths_;
        FileID next_id_ = 1;
    };

} // namespace cora::core

#endif // CORA_SUPPORT_SOURCEMANAGER_H
