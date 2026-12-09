#include <Cora/Driver/Driver.h>

#include <catch2/catch_test_macros.hpp>

#include <sstream>
#include <string>
#include <vector>

#include <fstream>
#include <iterator>
#include <utility>

using cora::driver::ColorMode;
using cora::driver::DiagnosticFormat;
using cora::driver::Driver;
using cora::driver::DriverOptions;
using cora::driver::parse_driver_options;

namespace
{
    struct Arguments
    {
        std::vector<std::string> storage;
        std::vector<char *> argv;

        explicit Arguments(std::vector<std::string> values)
            : storage(std::move(values))
        {
            argv.reserve(storage.size());
            for (std::string &value : storage)
            {
                argv.push_back(value.data());
            }
        }

        [[nodiscard]] int argc() const
        {
            return static_cast<int>(argv.size());
        }
    };
} // namespace

TEST_CASE("Driver option parser accepts long and short forms",
          "[driver][cli]")
{
    Arguments args({"cora", "-j4", "--check", "-o", "out.cir",
                    "--color=never", "--diagnostic-format", "json", "--Werror",
                    "first.cora", "second.cora"});
    DriverOptions options;
    std::string error;
    REQUIRE(parse_driver_options(args.argc(), args.argv.data(), options, error));
    REQUIRE(error.empty());
    REQUIRE(options.jobs == 4);
    REQUIRE(options.check);
    REQUIRE_FALSE(options.emit_cir);
    REQUIRE(options.output == "out.cir");
    REQUIRE(options.color == ColorMode::Never);
    REQUIRE(options.diagnostic_format == DiagnosticFormat::Json);
    REQUIRE(options.warnings_as_errors);
    REQUIRE(options.inputs.size() == 2);
    REQUIRE(options.inputs.front() == "first.cora");
}

TEST_CASE("Driver option parser handles --jobs, --output, and --",
          "[driver][cli]")
{
    Arguments args({"cora", "--jobs", "2", "--output=artifact.cir", "--",
                    "-weird-name.cora"});
    DriverOptions options;
    std::string error;
    REQUIRE(parse_driver_options(args.argc(), args.argv.data(), options, error));
    REQUIRE(options.jobs == 2);
    REQUIRE(options.output == "artifact.cir");
    REQUIRE(options.inputs.size() == 1);
    REQUIRE(options.inputs.front() == "-weird-name.cora");
}

TEST_CASE("Driver option parser rejects invalid input", "[driver][cli]")
{
    DriverOptions options;
    std::string error;

    Arguments unknown({"cora", "--unknown"});
    REQUIRE_FALSE(
        parse_driver_options(unknown.argc(), unknown.argv.data(), options, error));
    REQUIRE(error.find("unknown option") != std::string::npos);

    Arguments bad_jobs({"cora", "--jobs", "many"});
    REQUIRE_FALSE(
        parse_driver_options(bad_jobs.argc(), bad_jobs.argv.data(), options, error));
    REQUIRE(error.find("invalid job count") != std::string::npos);

    Arguments bad_color({"cora", "--color=rainbow"});
    REQUIRE_FALSE(
        parse_driver_options(bad_color.argc(), bad_color.argv.data(), options, error));
    REQUIRE(error.find("invalid color mode") != std::string::npos);

    Arguments missing_output({"cora", "-o"});
    REQUIRE_FALSE(parse_driver_options(missing_output.argc(),
                                       missing_output.argv.data(), options,
                                       error));
    REQUIRE(error.find("missing value") != std::string::npos);
}

TEST_CASE("Driver prints help and version", "[driver][cli]")
{
    std::ostringstream out;
    std::ostringstream err;

    Arguments help({"cora", "--help"});
    REQUIRE(Driver{}.run(help.argc(), help.argv.data(), out, err) == 0);
    REQUIRE(out.str().find("usage: cora") != std::string::npos);
    REQUIRE(err.str().empty());

    out.str({});
    Arguments version({"cora", "--version"});
    REQUIRE(Driver{}.run(version.argc(), version.argv.data(), out, err) == 0);
    REQUIRE(out.str().find("cora 0.1.0") != std::string::npos);
}

TEST_CASE("Driver rejects runs without input files", "[driver][cli]")
{
    std::ostringstream out;
    std::ostringstream err;
    Arguments args({"cora", "--check"});
    REQUIRE(Driver{}.run(args.argc(), args.argv.data(), out, err) == 2);
    REQUIRE(err.str().find("no input files") != std::string::npos);
}

TEST_CASE("Driver compiles multiple files in parallel", "[driver][parallel]")
{
    const std::string basic =
        std::string(CORA_SOURCE_DIR) + "/example/basic.cora";
    const std::string hello =
        std::string(CORA_SOURCE_DIR) + "/example/hello.cora";

    std::ostringstream out;
    std::ostringstream err;
    Arguments args({"cora", "-j", "2", "--check", basic, hello});
    REQUIRE(Driver{}.run(args.argc(), args.argv.data(), out, err) == 0);
    REQUIRE(err.str().empty());
    REQUIRE(out.str().find(basic) != std::string::npos);
    REQUIRE(out.str().find(hello) != std::string::npos);
    REQUIRE(out.str().find(": ok") != std::string::npos);
}

TEST_CASE("Driver writes CIR to an output file", "[driver][output]")
{
    const std::string hello =
        std::string(CORA_SOURCE_DIR) + "/example/hello.cora";
    const std::string output =
        std::string(CORA_SOURCE_DIR) + "/build/driver-output.cir";

    std::ostringstream out;
    std::ostringstream err;
    Arguments args({"cora", "-o", output, hello});
    REQUIRE(Driver{}.run(args.argc(), args.argv.data(), out, err) == 0);
    REQUIRE(err.str().empty());

    std::ifstream file(output, std::ios::binary);
    REQUIRE(file.good());
    const std::string contents{std::istreambuf_iterator<char>(file),
                               std::istreambuf_iterator<char>()};
    REQUIRE(contents.find("; CIR") != std::string::npos);
    REQUIRE(contents.find("= function") != std::string::npos);
    REQUIRE(contents.find(hello) != std::string::npos);
}
