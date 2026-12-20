/**
 * @file CompUnit.h
 * @brief Defines one source-file unit and the per-file front-end state used by
 *        the parallel compilation driver.
 */
#ifndef CORA_DRIVER_COMPUNIT_H
#define CORA_DRIVER_COMPUNIT_H

#include <Cora/AST/AST.h>
#include <Cora/CIR/CIR.h>

#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <vector>

namespace cora::driver {

/// @brief Sentinel for an import with no resolved target unit/module.
inline constexpr std::uint32_t INVALID_IMPORT_TARGET =
    std::numeric_limits<std::uint32_t>::max();

/// @brief Lifecycle of one source unit in a compilation.
enum class UnitState : std::uint8_t {
    Preloaded,  ///< Source is available in memory but not scheduled yet.
    Queued,     ///< A front-end job is pending.
    Running,    ///< A worker owns the unit.
    Done,       ///< Parsing and AstGen completed.
    Failed,     ///< Loading, parsing, or lowering failed.
};

/**
 * @brief One source file and its front-end products.
 *
 * A unit is exclusively owned by one front-end worker while its job runs.
 * After `Compilation::compile()` reaches quiescence, the unit is read-only.
 */
struct Unit final {
    std::size_t id = 0;  ///< Stable table index.
    bool is_root = false;  ///< True for a command-line input.
    std::size_t root_index = std::numeric_limits<std::size_t>::max();
    bool has_source = false;  ///< Source text was supplied in memory.
    bool scheduled = false;   ///< A front-end job was submitted.

    UnitState state = UnitState::Preloaded;  ///< Front-end lifecycle.
    std::string path;                        ///< Display path for diagnostics.
    std::string canonical_path;              ///< Deduplication key.
    std::string module_name;                 ///< Module name used by Sema.
    std::string source;                      ///< Source text.

    ast::AST ast;              ///< Parsed syntax tree.
    cir::Module cir;           ///< Generated CIR.

    /// @brief Resolved import targets, aligned with `cir.imports`.
    ///
    /// During front-end work these are raw unit IDs; after compilation they are
    /// remapped to indices in the deterministic module order.
    std::vector<std::uint32_t> import_targets;
    std::vector<std::string> errors;  ///< Front-end error messages.
};

}  // namespace cora::driver

#endif  // CORA_DRIVER_COMPUNIT_H
