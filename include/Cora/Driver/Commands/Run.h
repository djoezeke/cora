#ifndef CORA_DRIVER_COMMANDS_RUN_H
#define CORA_DRIVER_COMMANDS_RUN_H

#include <Cora/Driver/Argparse.h>

#include <cstddef>
#include <string>
#include <vector>

namespace cora::driver {

/// @brief `cora run [options] [-- args...]`: build and run a package binary.
struct Run {
    static constexpr Meta meta{"run", "Build and run the current package",
                               "Build", "r"};

    struct Options {
        std::string package;                    ///< Package selected with -p.
        std::string bin;                        ///< Binary target selected with --bin.
        bool release = false;                   ///< Use the optimized build.
        std::vector<std::string> program_args;  ///< Arguments after `--`.
    };

    static void declare(argparse::Typed<Options>& cli) {
        cli.add(&Options::package, "-p", "--package")
            .metavar("NAME")
            .help("Package to run");
        cli.add(&Options::bin, "--bin")
            .metavar("NAME")
            .help("Binary target to run");
        cli.add(&Options::release, "-r", "--release")
            .action("store_true")
            .help("Run the optimized build");
        cli.add(&Options::program_args, "args")
            .nargs('*')
            .help("Arguments for the program (after --)");
    }

    static int run(const Options& options, Env& env) {
        if (!env.quiet) {
            env.out << "     Running "
                    << (options.release ? "release" : "debug");
            if (!options.package.empty()) {
                env.out << " package=" << options.package;
            }
            if (!options.bin.empty()) {
                env.out << " bin=" << options.bin;
            }
            env.out << " args=[";
            for (std::size_t index = 0; index < options.program_args.size();
                 ++index) {
                if (index != 0) {
                    env.out << ',';
                }
                env.out << options.program_args[index];
            }
            env.out << "]\n";
        }
        return 0;
    }
};

}  // namespace cora::driver

#endif  // CORA_DRIVER_COMMANDS_RUN_H
