/**
 * @file Compilation.h
 * @brief Declares the parallel compilation session: a unit table, a worker
 *        pool, dynamic import loading, and whole-program Sema orchestration.
 */
#ifndef CORA_DRIVER_COMPILATION_H
#define CORA_DRIVER_COMPILATION_H

#include <Cora/Driver/CompUnit.h>
#include <Cora/Sema/Sema.h>
#include <Cora/Support/InternPool.h>
#include <Cora/Core/ThreadPool.h>

#include <cstddef>
#include <memory>
#include <string>
#include <vector>

namespace cora::driver {

/// @brief Options controlling one compilation session.
struct CompilationOptions {
    std::size_t jobs = 0;  ///< Worker count; zero selects hardware concurrency.
    bool parallel = true;  ///< Disable worker phases when false.
    std::vector<std::string> search_paths;  ///< Import search directories.
};

/// @brief One front-end error attributed to a source path.
struct FrontEndDiagnostic {
    std::string path;     ///< Unit display path.
    std::string message;  ///< Formatted message.
};

/**
 * @brief Parallel source-to-AIR compilation session.
 *
 * Root files are registered before `compile()`. During `compile()` each unit
 * runs lex/parse/AstGen on the worker pool; discovered imports add more units
 * and jobs until the transitive closure is quiescent. Units are then ordered
 * deterministically and handed to Sema, whose declaration phase is serial and
 * whose function-body phase uses the same worker pool.
 */
class Compilation final {
   public:
    explicit Compilation(CompilationOptions options = {});
    ~Compilation();

    Compilation(const Compilation&) = delete;
    Compilation& operator=(const Compilation&) = delete;

    /**
     * @brief Registers a command-line source file.
     *
     * The file is read by a front-end worker during `compile()`.
     *
     * @param[in] path Filesystem path.
     * @return Unit ID, or `SIZE_MAX` when the path is empty.
     */
    std::size_t add_root_file(std::string path);

    /**
     * @brief Registers an in-memory root source file.
     *
     * @param[in] path Display and import-resolution path.
     * @param[in] source Source text.
     * @param[in] module_name Module name; empty derives it from `path`.
     * @return Unit ID, or `SIZE_MAX` when the path is empty.
     */
    std::size_t add_root_source(std::string path, std::string source,
                                std::string module_name = {});

    /**
     * @brief Preloads a non-root unit that imports can resolve by module name.
     *
     * Useful for embedders and tests that want to supply imported modules
     * in memory.
     *
     * @param[in] module_name Name used by `import`.
     * @param[in] path Display and import-resolution path.
     * @param[in] source Source text.
     * @return Unit ID, or `SIZE_MAX` when `module_name` or `path` is empty.
     */
    std::size_t add_source_unit(std::string module_name, std::string path,
                                std::string source);

    /**
     * @brief Runs the parallel front end and semantic analysis.
     *
     * @return True when the front end completed without a fatal error. Sema
     *         diagnostics still have to be checked through `analysis().ok()`.
     */
    bool compile();

    /// @brief Returns true when `compile()` completed the front end cleanly.
    [[nodiscard]] bool frontEndSucceeded() const noexcept;

    /// @brief Returns front-end errors in deterministic unit order.
    [[nodiscard]] const std::vector<FrontEndDiagnostic>& frontEndDiagnostics()
        const noexcept;

    /// @brief Returns the semantic-analysis result.
    [[nodiscard]] const sema::Result& analysis() const noexcept;

    /// @brief Returns the shared canonical intern pool.
    [[nodiscard]] support::InternPool& pool() noexcept;
    [[nodiscard]] const support::InternPool& pool() const noexcept;

    /// @brief Returns reachable units in deterministic module order.
    [[nodiscard]] const std::vector<Unit*>& orderedUnits() const noexcept;

    /// @brief Returns the active worker count selected by the options.
    [[nodiscard]] std::size_t workerCount() const noexcept;

   private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace cora::driver

#endif  // CORA_DRIVER_COMPILATION_H
