/**
 * @file Module.h
 * @brief Defines the package-level module graph node: member files, ordered
 *        import search directories, cache root, and explicit import links.
 *
 * Modules are owned by `CompUnit` and referenced by raw pointer from files and
 * import tables. Their addresses never change, which is why the type is
 * non-copyable and non-movable. Mutation is serialized by the owning unit.
 */
#ifndef CORA_SUPPORT_MODULE_H
#define CORA_SUPPORT_MODULE_H

#include <Cora/Support/SourceLocation.h>

#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

/** @brief Top-level compilation orchestration and shared front-end services. */
namespace cora
{

    /**
     * @brief One Cora package/module in a compilation.
     *
     * A module owns a set of source files that share import search paths,
     * cache directories, and an import table. It mirrors Zig's `Module`: the
     * module is a package-level unit, while `CompUnit::File` tracks the
     * per-file parse/lower state.
     *
     * Modules are owned by `CompUnit` (which stores them in
     * `std::unique_ptr`s) and referenced by raw pointer from files. The class
     * is therefore non-copyable and non-movable so those addresses stay
     * stable for the lifetime of the compilation. Fields are intentionally
     * public because modules are plain graph nodes; mutation is serialized by
     * the owning compilation unit.
     */
    class Module
    {
    public:
        /**
         * @brief Creates an empty module.
         *
         * @param[in] name Human-readable package name, such as `app` or `std`.
         * @param[in] root_file Root source file, or `core::INVALID_FILE_ID`.
         * @param[in] is_root True when this is a top-level input package.
         */
        explicit Module(std::string name,
                        core::FileID root_file = core::INVALID_FILE_ID,
                        bool is_root = false);

        Module(const Module &) = delete; ///< Address-stable graph node; not copyable.
        Module &operator=(const Module &) = delete; ///< Address-stable graph node; not copyable.
        Module(Module &&) = delete; ///< Address-stable graph node; not movable.
        Module &operator=(Module &&) = delete; ///< Address-stable graph node; not movable.
        ~Module() = default; ///< Releases the import table and path storage.

        /// @brief Returns the module's package name.
        [[nodiscard]] const std::string &name() const noexcept { return name_; }

        /// @brief Returns the root source file, or `INVALID_FILE_ID` if unset.
        [[nodiscard]] core::FileID root_file() const noexcept { return root_file_; }

        /// @brief Sets the root source file.
        void set_root_file(core::FileID file) noexcept { root_file_ = file; }

        /// @brief Returns true when the module is a top-level compilation input.
        [[nodiscard]] bool is_root() const noexcept { return is_root_; }

        /// @brief Marks the module as a top-level compilation input.
        void set_root(bool root) noexcept { is_root_ = root; }

        /// @brief Returns every source file registered with this module.
        [[nodiscard]] const std::vector<core::FileID> &files() const noexcept
        {
            return files_;
        }

        /**
         * @brief Adds a source file to the module.
         *
         * Duplicate IDs are ignored, so callers may register a file before
         * and after resolving it without creating duplicate entries.
         *
         * @param[in] file Source file to add.
         * @return True when the file was newly added.
         */
        bool add_file(core::FileID file);

        /// @brief Returns true when `file` belongs to this module.
        [[nodiscard]] bool contains(core::FileID file) const noexcept;

        /// @brief Returns the absolute or working-directory-relative import
        /// search directories, in priority order.
        [[nodiscard]] const std::vector<std::string> &search_dirs() const noexcept
        {
            return search_dirs_;
        }

        /**
         * @brief Adds an import search directory.
         *
         * Empty paths are ignored. The path is stored verbatim; callers that
         * need canonical paths should resolve them before adding.
         *
         * @param[in] directory Directory to search for imported modules.
         */
        void add_search_dir(std::string directory);

        /// @brief Returns the cache directory associated with the module.
        [[nodiscard]] const std::string &cache_dir() const noexcept
        {
            return cache_dir_;
        }

        /// @brief Sets the module's cache directory (empty disables caching).
        void set_cache_dir(std::string directory);

        /**
         * @brief Registers an explicit import name to module mapping.
         *
         * An explicit mapping takes precedence over filesystem search when an
         * `import "name"` declaration is resolved.
         *
         * @param[in] import_name Spelling used by `import`.
         * @param[in] module Imported module; must outlive this module.
         * @return True when the mapping was added or replaced.
         */
        bool add_import(std::string import_name, Module *module);

        /**
         * @brief Finds an explicit import mapping.
         *
         * @param[in] import_name Spelling used by `import`.
         * @return The mapped module, or `nullptr` when no explicit mapping
         *         exists.
         */
        [[nodiscard]] Module *find_import(std::string_view import_name) const;

        /// @brief Returns the explicit import table.
        [[nodiscard]] const std::unordered_map<std::string, Module *> &
        imports() const noexcept
        {
            return imports_;
        }

        /**
         * @brief Converts an import spelling into a relative source path.
         *
         * `std::io` becomes `std/io.cora`; an existing `.cora` suffix is
         * preserved and backslashes become forward slashes. Empty spellings
         * return an empty string.
         *
         * @param[in] import_name Module spelling from an `import` declaration.
         * @return Relative path with forward slashes, or an empty string.
         */
        [[nodiscard]] static std::string import_to_path(
            std::string_view import_name);

        /**
         * @brief Builds the ordered candidate paths for an import.
         *
         * The importer's directory is tried first, followed by every search
         * directory in registration order. Absolute import spellings bypass
         * the search directories.
         *
         * @param[in] import_name Module spelling from an `import` declaration.
         * @param[in] importer_dir Directory containing the importing file.
         * @return Candidate paths, most specific first.
         */
        [[nodiscard]] std::vector<std::string>
        import_candidates(std::string_view import_name,
                          std::string_view importer_dir) const;

    private:
        std::string name_;                          ///< Package name.
        core::FileID root_file_ = core::INVALID_FILE_ID; ///< Root source file.
        bool is_root_ = false;                      ///< Top-level input flag.
        std::vector<core::FileID> files_;           ///< Member source files.
        std::vector<std::string> search_dirs_;      ///< Import search paths.
        std::string cache_dir_;                     ///< Cache root for artifacts.
        std::unordered_map<std::string, Module *> imports_; ///< Explicit imports.
    };

} // namespace cora

#endif // CORA_SUPPORT_MODULE_H
