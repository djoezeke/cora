/**
 * @file Driver.h
 * @brief Declares the Cora command-line driver: option parsing, source-to-CIR
 *        lowering, and the top-level `run` entry point.
 *
 * The driver is the user-facing shell around the front end. It extends the
 * generic command-table front controller with Cora's global options, parses
 * argv, loads each input, parses and lowers it, and prints either CIR, AIR, or
 * diagnostics. `lower_source` is the reusable single-buffer pipeline used by
 * tests and embedders.
 */
#ifndef CORA_DRIVER_DRIVER_H
#define CORA_DRIVER_DRIVER_H

#include <Cora/Driver/Argparse.h>

#include <cstddef>
#include <cstdint>
#include <iosfwd>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace cora::ast {
struct AST;  ///< Parsed syntax tree.
}

namespace cora::cir {
struct Module;  ///< Lowered chunked representation.
}

/** @brief Command-line driver. */
namespace cora::driver {
/**
 * @brief When ANSI color is used in terminal output.
 */
enum class ColorMode : std::uint8_t {
    Auto,    ///< Color only when the destination is a terminal.
    Always,  ///< Always emit ANSI escapes.
    Never,   ///< Never emit ANSI escapes.
};

/**
 * @brief Diagnostic output format selected on the command line.
 */
enum class DiagnosticFormat : std::uint8_t {
    Text,  ///< Human-readable terminal output.
    Json,  ///< Machine-readable JSON.
};

/**
 * @brief Parsed command-line configuration.
 */
struct DriverOptions {
    std::vector<std::string> inputs;    ///< Input source paths.
    std::string output;                 ///< Output path; empty means stdout.
    std::size_t jobs = 0;               ///< Worker count; 0 selects hardware concurrency.
    bool emit_cir = true;               ///< Print lowered CIR.
    bool emit_air = false;              ///< Print analyzed AIR.
    bool check = false;                 ///< Parse/lower without emitting.
    bool warnings_as_errors = false;    ///< Promote warnings to errors.
    ColorMode color = ColorMode::Auto;  ///< Color policy.
    DiagnosticFormat diagnostic_format =
        DiagnosticFormat::Text;  ///< Diagnostic format.
    bool show_help = false;      ///< Print usage and exit.
    bool show_version = false;   ///< Print version and exit.
};

/**
 * @brief Parses command-line arguments.
 *
 * @param[in] argc Argument count.
 * @param[in] argv Argument vector; must contain `argc` entries.
 * @param[out] options Parsed configuration.
 * @param[out] error Failure text when parsing fails.
 * @return True when every argument was accepted.
 */
[[nodiscard]] bool parse_driver_options(int argc, char** argv,
                                        DriverOptions& options,
                                        std::string& error);

/// @brief Returns the usage text printed by `--help`.
[[nodiscard]] std::string driver_usage();
/// @brief Returns the version line printed by `--version`.
[[nodiscard]] std::string driver_version();

/**
 * @brief Global options accepted before or after a command name.
 *
 * Each parse stage creates its own instance; the parsed values are merged into
 * the command environment before the command runs.
 */
struct GlobalFlags final : GlobalOptions {
    int verbose = 0;        ///< Verbosity level from -v/--verbose.
    bool quiet = false;     ///< Suppress non-essential output.
    std::string color;      ///< Color policy; empty means unchanged.
    std::string directory;  ///< Working directory from -C/--directory.

    /// @brief Declares the global options on the root parser.
    void declare(argparse::ArgumentParser& parser) override;

    /// @brief Declares the global options on a command's global-options group.
    void declare(argparse::ArgumentParser::ArgumentGroup& group) override;

    /// @brief Applies parsed values to the command environment.
    void merge(Env& env) override;

    /// @brief Compatibility spelling for applying parsed values to `env`.
    void merge_into(Env& env) const;
};

/**
 * @brief Cora-specific command-line front controller.
 *
 * Inherits the generic command-table dispatcher and supplies Cora's global
 * options and command registry. The root invocation compiles source files
 * directly; `run`, `fmt`, and `vet` are dispatched through the registry.
 */
class Driver final : public Application {
   public:
    Driver() noexcept;

    using Application::run;

    /**
     * @brief Parses and lowers one in-memory source buffer.
     *
     * Lexes and parses `source` into `ast`, converts parse errors into
     * text in `error`, then lowers the tree into `module`.
     *
     * @param[in] source Source text.
     * @param[in,out] ast Tree that receives the parse result.
     * @param[in,out] module Representation that receives the lowered file.
     * @param[out] error First failure summary, or empty on success.
     * @param[in] source_name Display name for diagnostics; empty means
     *        a synthetic name.
     * @return True when parsing and lowering both succeeded.
     */
    [[nodiscard]] static bool lower_source(std::string_view source,
                                           ast::AST& ast, cir::Module& module,
                                           std::string& error,
                                           std::string_view source_name = {});

    /**
     * @brief Compiles with already-parsed options.
     *
     * @param[in] options Fully validated compiler options.
     * @param[in,out] out Normal-output stream.
     * @param[in,out] err Diagnostic/error stream.
     * @return Process exit code: 0 success, 1 failure, 2 usage error.
     */
    int execute(const DriverOptions& options, std::ostream& out,
                std::ostream& err) const;

    /**
     * @brief Runs the command-line compiler.
     *
     * @param[in] argc Argument count.
     * @param[in] argv Argument vector.
     * @param[in,out] out Normal-output stream.
     * @param[in,out] err Diagnostic/error stream.
     * @return Process exit code: 0 on success, nonzero on failure.
     */
    int run(int argc, char** argv, std::ostream& out,
            std::ostream& err) const;

    /// @overload
    int run(int argc, const char* const* argv, std::ostream& out,
            std::ostream& err) const;

    /// @brief Creates Cora's global-option storage for one parse stage.
    [[nodiscard]] std::unique_ptr<GlobalOptions> createGlobalOptions()
        const override;

   protected:
    /// @brief Maps legacy spellings (for example bare `--color`) for the
    ///        generic parser.
    [[nodiscard]] std::vector<std::string> normalizeArguments(
        int argc, const char* const* argv) const override;
};

}  // namespace cora::driver

#endif  // CORA_DRIVER_DRIVER_H
