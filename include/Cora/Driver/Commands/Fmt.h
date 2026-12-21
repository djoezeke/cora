#ifndef CORA_DRIVER_COMMANDS_FMT_H
#define CORA_DRIVER_COMMANDS_FMT_H

#include <Cora/Driver/Argparse.h>

#include <cstddef>
#include <string>
#include <vector>

namespace cora::driver {

/// @brief `cora fmt [--check] [--exclude PATH]... [paths...]`.
struct Fmt {
    static constexpr Meta meta{"fmt", "Format the source files", ""};

    struct Options {
        bool check = false;                ///< Report without writing changes.
        std::vector<std::string> exclude;  ///< Paths excluded from formatting.
        std::vector<std::string> paths;    ///< Files or directories to format.
    };

    static void declare(argparse::Typed<Options>& cli) {
        cli.add(&Options::check, "--check")
            .action("store_true")
            .help("Only report files that would change (exit 1 if any)");
        cli.add(&Options::exclude, "--exclude")
            .metavar("PATH")
            .action("append")
            .help("Exclude a file or directory (repeatable)");
        cli.add(&Options::paths, "paths")
            .nargs('*')
            .help("Files or directories to format");
    }

    static int run(const Options& options, Env& env) {
        // The formatter pass is not wired into the front end yet. Keep the
        // command side-effect free while validating its full option surface.
        if (env.verbosity > 0 && !env.quiet) {
            env.out << "fmt: " << options.paths.size() << " path(s)";
            if (!options.exclude.empty()) {
                env.out << ", " << options.exclude.size()
                        << " exclusion(s)";
            }
            env.out << (options.check ? " (check)" : "") << '\n';
        }
        return 0;
    }
};

}  // namespace cora::driver

#endif  // CORA_DRIVER_COMMANDS_FMT_H
