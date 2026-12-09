#ifndef CORA_DRIVER_DRIVER_H
#define CORA_DRIVER_DRIVER_H

#include <cstddef>
#include <cstdint>
#include <iosfwd>
#include <string>
#include <string_view>
#include <vector>

namespace cora::ast
{
    struct AST;
}

namespace cora::cir
{
    class CIR;
}

namespace cora::driver
{
    enum class ColorMode : std::uint8_t
    {
        Auto,
        Always,
        Never,
    };

    enum class DiagnosticFormat : std::uint8_t
    {
        Text,
        Json,
    };

    /// Command-line configuration produced by `parse_driver_options`.
    struct DriverOptions
    {
        std::vector<std::string> inputs;
        std::string output;
        std::size_t jobs = 0; ///< 0 selects the hardware default.
        bool emit_cir = true;
        bool check = false;
        bool warnings_as_errors = false;
        ColorMode color = ColorMode::Auto;
        DiagnosticFormat diagnostic_format = DiagnosticFormat::Text;
        bool show_help = false;
        bool show_version = false;
    };

    /// Parse `argv` into `options`. Returns false and fills `error` when an
    /// argument is malformed or an option is missing its value.
    [[nodiscard]] bool parse_driver_options(int argc, char **argv,
                                            DriverOptions &options,
                                            std::string &error);

    [[nodiscard]] std::string driver_usage();
    [[nodiscard]] std::string driver_version();

    class Driver
    {
    public:
        [[nodiscard]] static bool lower_source(std::string_view source,
                                               ast::AST &ast, cir::CIR &cir,
                                               std::string &error,
                                               std::string_view source_name = {});

        int run(int argc, char **argv, std::ostream &out,
                std::ostream &err) const;
    };

} // namespace cora::driver

#endif // CORA_DRIVER_DRIVER_H
