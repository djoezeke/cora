#ifndef CORA_DRIVER_COMMANDS_VET_H
#define CORA_DRIVER_COMMANDS_VET_H

#include <Cora/Driver/Argparse.h>
#include <Cora/Driver/Driver.h>

#include <string>
#include <vector>

namespace cora::driver {

/// @brief `cora vet [--check] [paths...]`: static analysis of source files.
struct Vet {
    static constexpr Meta meta{"vet", "Analyze source files for problems", ""};

    struct Options {
        bool check = false;               ///< Run the static checks.
        std::vector<std::string> paths;   ///< Source files or directories.
    };

    static void declare(argparse::Typed<Options>& cli) {
        cli.add(&Options::check, "--check")
            .action("store_true")
            .help("Run static analysis checks without emitting output");
        cli.add(&Options::paths, "paths")
            .nargs('*')
            .help("Files or directories to check");
    }

    static int run(const Options& options, Env& env) {
        DriverOptions driver_options;
        driver_options.inputs = options.paths;
        driver_options.check = options.check;
        driver_options.emit_cir = false;
        driver_options.emit_air = false;
        if (env.color == "always") {
            driver_options.color = ColorMode::Always;
        } else if (env.color == "never") {
            driver_options.color = ColorMode::Never;
        } else {
            driver_options.color = ColorMode::Auto;
        }
        return Driver{}.execute(driver_options, env.out, env.err);
    }
};

}  // namespace cora::driver

#endif  // CORA_DRIVER_COMMANDS_VET_H
