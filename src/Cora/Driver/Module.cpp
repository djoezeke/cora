/**
 * @file Module.cpp
 * @brief Implements the package/module graph used by `Compilation` and
 *        `CompUnit`.
 *
 * The implementation deliberately contains no filesystem access: callers pass
 * already-resolved directories, which keeps module graph construction
 * deterministic and testable. Path joining and import-spelling translation
 * live here because both `Compilation` and `CompUnit` need identical
 * candidate ordering.
 */

#include <Cora/Support/Module.h>

#include <algorithm>
#include <filesystem>
#include <utility>

namespace cora
{
    namespace
    {
        /**
         * @brief Returns true when `text` ends with `suffix`.
         *
         * @param[in] text Text to inspect.
         * @param[in] suffix Suffix to match.
         * @return True when the suffix matches.
         */
        [[nodiscard]] bool has_suffix(std::string_view text,
                                      std::string_view suffix) noexcept
        {
            return text.size() >= suffix.size() &&
                   text.substr(text.size() - suffix.size()) == suffix;
        }

        /**
         * @brief Joins a directory and a relative path using generic
         *        (forward-slash) separators.
         *
         * @param[in] directory Base directory; may be empty.
         * @param[in] relative Relative path to append.
         * @return Joined path, or `relative` when `directory` is empty.
         */
        [[nodiscard]] std::string join_path(std::string_view directory,
                                            std::string_view relative)
        {
            if (directory.empty())
            {
                return std::string(relative);
            }
            std::filesystem::path result(directory);
            result /= std::filesystem::path(relative);
            return result.generic_string();
        }
    } // namespace

    Module::Module(std::string name, core::FileID root_file, bool is_root)
        : name_(std::move(name)), root_file_(root_file), is_root_(is_root)
    {
        if (root_file_ != core::INVALID_FILE_ID)
        {
            files_.push_back(root_file_);
        }
    }

    bool Module::add_file(core::FileID file)
    {
        if (file == core::INVALID_FILE_ID)
        {
            return false;
        }
        if (std::find(files_.begin(), files_.end(), file) != files_.end())
        {
            return false;
        }
        files_.push_back(file);
        return true;
    }

    bool Module::contains(core::FileID file) const noexcept
    {
        return std::find(files_.begin(), files_.end(), file) != files_.end();
    }

    void Module::add_search_dir(std::string directory)
    {
        if (directory.empty())
        {
            return;
        }
        if (std::find(search_dirs_.begin(), search_dirs_.end(), directory) ==
            search_dirs_.end())
        {
            search_dirs_.push_back(std::move(directory));
        }
    }

    void Module::set_cache_dir(std::string directory)
    {
        cache_dir_ = std::move(directory);
    }

    bool Module::add_import(std::string import_name, Module *module)
    {
        if (import_name.empty() || module == nullptr)
        {
            return false;
        }
        imports_[std::move(import_name)] = module;
        return true;
    }

    Module *Module::find_import(std::string_view import_name) const
    {
        const auto found = imports_.find(std::string(import_name));
        return found == imports_.end() ? nullptr : found->second;
    }

    std::string Module::import_to_path(std::string_view import_name)
    {
        if (import_name.empty())
        {
            return {};
        }

        std::string path;
        path.reserve(import_name.size() + 5);
        for (std::size_t index = 0; index < import_name.size(); ++index)
        {
            if (import_name[index] == ':' && index + 1 < import_name.size() &&
                import_name[index + 1] == ':')
            {
                path.push_back('/');
                ++index;
            }
            else if (import_name[index] == '\\')
            {
                path.push_back('/');
            }
            else
            {
                path.push_back(import_name[index]);
            }
        }
        if (!has_suffix(path, ".cora"))
        {
            path += ".cora";
        }
        return path;
    }

    std::vector<std::string>
    Module::import_candidates(std::string_view import_name,
                              std::string_view importer_dir) const
    {
        std::vector<std::string> candidates;
        const std::string relative = import_to_path(import_name);
        if (relative.empty())
        {
            return candidates;
        }

        if (std::filesystem::path(relative).is_absolute())
        {
            candidates.push_back(relative);
            return candidates;
        }

        candidates.push_back(join_path(importer_dir, relative));
        for (const std::string &directory : search_dirs_)
        {
            const std::string candidate = join_path(directory, relative);
            if (std::find(candidates.begin(), candidates.end(), candidate) ==
                candidates.end())
            {
                candidates.push_back(candidate);
            }
        }
        return candidates;
    }

} // namespace cora
