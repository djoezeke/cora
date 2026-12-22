#ifndef CORA_DRIVER_COMMANDS_RUN_H
#define CORA_DRIVER_COMMANDS_RUN_H

#include <Cora/Driver/Argparse.h>
#include <Cora/Driver/Driver.h>

#include <algorithm>
#include <cstddef>
#include <ostream>
#include <string>
#include <string_view>
#include <vector>

namespace cora::driver {

namespace run_detail {

/// @brief Removes leading and trailing ASCII whitespace.
[[nodiscard]] inline std::string_view trim(std::string_view text) {
    while (!text.empty() &&
           (text.front() == ' ' || text.front() == '\t' ||
            text.front() == '\r' || text.front() == '\n')) {
        text.remove_prefix(1);
    }
    while (!text.empty() &&
           (text.back() == ' ' || text.back() == '\t' ||
            text.back() == '\r' || text.back() == '\n')) {
        text.remove_suffix(1);
    }
    return text;
}

/// @brief Splits comma/space separated values into individual entries.
inline void appendSplit(std::vector<std::string>& out,
                        const std::vector<std::string>& values) {
    for (const std::string& value : values) {
        std::string current;
        const auto flush = [&]() {
            const std::string_view item = trim(current);
            if (!item.empty()) {
                out.emplace_back(item);
            }
            current.clear();
        };
        for (const char ch : value) {
            if (ch == ',' || ch == ' ' || ch == '\t' || ch == '\r' ||
                ch == '\n') {
                flush();
            } else {
                current.push_back(ch);
            }
        }
        flush();
    }
}

/// @brief Joins a list with commas.
[[nodiscard]] inline std::string join(const std::vector<std::string>& items) {
    std::string text;
    for (std::size_t index = 0; index < items.size(); ++index) {
        if (index != 0) {
            text += ',';
        }
        text += items[index];
    }
    return text;
}

/// @brief Renders a list in the compact `[a,b]` form used by run output.
[[nodiscard]] inline std::string bracketList(
    const std::vector<std::string>& items) {
    return "[" + join(items) + "]";
}

/// @brief Formats the selected build profile.
[[nodiscard]] inline std::string profileName(
    const std::string& profile, bool release) {
    if (!profile.empty()) {
        return profile;
    }
    return release ? "release" : "debug";
}

}  // namespace run_detail

/// @brief `cora run [options] [-- args...]`: build and run a package binary.
///
/// The option surface combines Cargo's target/profile switches with uv's
/// environment and project controls (`--project`, `--env-file`, `--with`,
/// `--group`, `--extra`, `--no-sync`, `--locked`, `--frozen`, `--offline`,
/// `--no-build`, and `--show-settings`).
struct Run {
    static constexpr Meta meta{"run", "Build and run the current package",
                               "Build", "r"};

    struct Options {
        std::string package;                    ///< Package selected with -p.
        std::string bin;                        ///< Binary target selected with --bin.
        std::string example;                    ///< Example target selected with --example.
        std::string test;                       ///< Test target selected with --test.
        std::string bench;                      ///< Benchmark target selected with --bench.
        bool lib = false;                       ///< Run the library target.
        bool all_targets = false;               ///< Select all targets.
        bool workspace = false;                 ///< Select the whole workspace.
        bool all_packages = false;              ///< uv-style alias for --workspace.
        std::string project;                    ///< Project directory from --project.
        bool no_project = false;                ///< Do not discover a project.
        std::string manifest_path;              ///< Path to cora.toml.
        std::string module;                     ///< Module target from -m/--module.
        bool release = false;                   ///< Use the optimized build.
        std::string profile;                    ///< Build profile name.
        std::vector<std::string> features;      ///< Feature list from -F/--features.
        bool all_features = false;              ///< Enable every feature.
        bool no_default_features = false;       ///< Disable default features.
        std::string target;                     ///< Target triple.
        int jobs = 0;                           ///< Worker count (0 = automatic).
        bool timings = false;                   ///< Print build timing information.
        std::vector<std::string> config;        ///< Configuration overrides.
        bool no_build = false;                  ///< Skip the build step.
        bool no_build_isolation = false;        ///< Disable isolated build environments.
        std::vector<std::string> no_build_packages;  ///< Packages not to build.
        bool no_sync = false;                   ///< Do not synchronize the environment.
        bool locked = false;                    ///< Require an unchanged lockfile.
        bool frozen = false;                    ///< Require locked and offline state.
        bool offline = false;                   ///< Do not access the network.
        bool no_cache = false;                  ///< Disable the build cache.
        bool refresh = false;                   ///< Refresh cached package metadata.
        bool isolated = false;                  ///< Ignore user/project configuration.
        bool no_env_file = false;               ///< Ignore project .env files.
        std::vector<std::string> env_files;     ///< Explicit environment files.
        std::vector<std::string> with;          ///< Additional dependencies.
        std::vector<std::string> with_editable; ///< Additional editable dependencies.
        std::vector<std::string> with_requirements;  ///< Requirements files.
        std::vector<std::string> groups;        ///< Dependency groups to include.
        std::vector<std::string> only_groups;   ///< Only these dependency groups.
        std::vector<std::string> no_groups;     ///< Dependency groups to exclude.
        bool no_default_groups = false;         ///< Disable default dependency groups.
        bool all_groups = false;                ///< Include all dependency groups.
        bool dev = false;                       ///< Include development dependencies.
        bool no_dev = false;                    ///< Exclude development dependencies.
        std::vector<std::string> extras;        ///< Optional extras to enable.
        std::vector<std::string> no_extras;     ///< Extras to disable.
        bool all_extras = false;                ///< Enable all optional extras.
        bool no_deps = false;                   ///< Do not include dependencies.
        bool no_progress = false;               ///< Disable progress output.
        bool dry_run = false;                   ///< Print what would run.
        bool show_settings = false;             ///< Print resolved settings and exit.
        bool version = false;                   ///< Print version information.
        std::vector<std::string> program_args;  ///< Arguments after `--`.
    };

    static void declare(argparse::Typed<Options>& cli) {
        cli.add(&Options::package, "-p", "--package")
            .metavar("NAME")
            .help("Package to run");
        cli.add(&Options::bin, "--bin")
            .metavar("NAME")
            .help("Binary target to run");
        cli.add(&Options::example, "--example")
            .metavar("NAME")
            .help("Example target to run");
        cli.add(&Options::test, "--test")
            .metavar("NAME")
            .help("Test target to run");
        cli.add(&Options::bench, "--bench")
            .metavar("NAME")
            .help("Benchmark target to run");
        cli.add(&Options::lib, "--lib")
            .action("store_true")
            .help("Run the library target");
        cli.add(&Options::all_targets, "--all-targets")
            .action("store_true")
            .help("Select all targets");
        cli.add(&Options::workspace, "--workspace")
            .action("store_true")
            .help("Run in the workspace root");
        cli.add(&Options::all_packages, "--all-packages")
            .action("store_true")
            .help("Run all workspace packages (uv compatibility)");
        cli.add(&Options::project, "--project")
            .metavar("PATH")
            .help("Run the project at PATH");
        cli.add(&Options::no_project, "--no-project")
            .action("store_true")
            .help("Do not discover a project");
        cli.add(&Options::manifest_path, "--manifest-path")
            .metavar("PATH")
            .help("Path to cora.toml");
        cli.add(&Options::module, "-m", "--module")
            .metavar("MODULE")
            .help("Run a module target");
        cli.add(&Options::release, "-r", "--release")
            .action("store_true")
            .help("Run the optimized build");
        cli.add(&Options::profile, "--profile")
            .metavar("NAME")
            .help("Build with the given profile");
        cli.add(&Options::features, "-F", "--features", "--feature")
            .metavar("LIST")
            .action("append")
            .help("Space or comma separated features (repeatable)");
        cli.add(&Options::all_features, "--all-features")
            .action("store_true")
            .help("Enable all features");
        cli.add(&Options::no_default_features, "--no-default-features")
            .action("store_true")
            .help("Disable default features");
        cli.add(&Options::target, "--target")
            .metavar("TRIPLE")
            .help("Build for the given target triple");
        cli.add(&Options::jobs, "-j", "--jobs")
            .metavar("N")
            .default_value(0)
            .help("Worker count (0 = hardware)");
        cli.add(&Options::timings, "--timings")
            .action("store_true")
            .help("Print timing information for the build");
        cli.add(&Options::config, "--config")
            .metavar("KEY=VALUE")
            .action("append")
            .help("Override a build configuration value (repeatable)");
        cli.add(&Options::no_build, "--no-build")
            .action("store_true")
            .help("Skip building before running");
        cli.add(&Options::no_build_isolation, "--no-build-isolation")
            .action("store_true")
            .help("Build without an isolated environment");
        cli.add(&Options::no_build_packages, "--no-build-package")
            .metavar("PACKAGE")
            .action("append")
            .help("Do not build PACKAGE (repeatable)");
        cli.add(&Options::no_sync, "--no-sync")
            .action("store_true")
            .help("Do not synchronize the environment before running");
        cli.add(&Options::locked, "--locked")
            .action("store_true")
            .help("Require cora.lock to be unchanged");
        cli.add(&Options::frozen, "--frozen")
            .action("store_true")
            .help("Require a locked and offline build");
        cli.add(&Options::offline, "--offline")
            .action("store_true")
            .help("Do not access the network");
        cli.add(&Options::no_cache, "--no-cache")
            .action("store_true")
            .help("Disable the build cache");
        cli.add(&Options::refresh, "--refresh")
            .action("store_true")
            .help("Refresh cached package metadata");
        cli.add(&Options::isolated, "--isolated")
            .action("store_true")
            .help("Ignore user and project configuration");
        cli.add(&Options::no_env_file, "--no-env-file")
            .action("store_true")
            .help("Ignore .env files");
        cli.add(&Options::env_files, "--env-file")
            .metavar("PATH")
            .action("append")
            .help("Load environment variables from PATH (repeatable)");
        cli.add(&Options::with, "--with")
            .metavar("EXTRA")
            .action("append")
            .help("Include an additional dependency (repeatable)");
        cli.add(&Options::with_editable, "--with-editable")
            .metavar("PATH")
            .action("append")
            .help("Include an editable dependency (repeatable)");
        cli.add(&Options::with_requirements, "--with-requirements")
            .metavar("PATH")
            .action("append")
            .help("Include dependencies from a requirements file (repeatable)");
        cli.add(&Options::groups, "--group")
            .metavar("GROUP")
            .action("append")
            .help("Include a dependency group (repeatable)");
        cli.add(&Options::only_groups, "--only-group")
            .metavar("GROUP")
            .action("append")
            .help("Include only this dependency group (repeatable)");
        cli.add(&Options::no_groups, "--no-group")
            .metavar("GROUP")
            .action("append")
            .help("Exclude a dependency group (repeatable)");
        cli.add(&Options::no_default_groups, "--no-default-groups")
            .action("store_true")
            .help("Disable default dependency groups");
        cli.add(&Options::all_groups, "--all-groups")
            .action("store_true")
            .help("Include all dependency groups");
        cli.add(&Options::dev, "--dev")
            .action("store_true")
            .help("Include development dependencies");
        cli.add(&Options::no_dev, "--no-dev")
            .action("store_true")
            .help("Exclude development dependencies");
        cli.add(&Options::extras, "--extra")
            .metavar("EXTRA")
            .action("append")
            .help("Enable an optional extra (repeatable)");
        cli.add(&Options::no_extras, "--no-extra")
            .metavar("EXTRA")
            .action("append")
            .help("Disable an optional extra (repeatable)");
        cli.add(&Options::all_extras, "--all-extras")
            .action("store_true")
            .help("Enable all optional extras");
        cli.add(&Options::no_deps, "--no-deps")
            .action("store_true")
            .help("Do not include dependencies");
        cli.add(&Options::no_progress, "--no-progress")
            .action("store_true")
            .help("Disable progress output");
        cli.add(&Options::dry_run, "-n", "--dry-run")
            .action("store_true")
            .help("Print the command without executing it");
        cli.add(&Options::show_settings, "--show-settings")
            .action("store_true")
            .help("Print resolved run settings and exit");
        cli.add(&Options::version, "-V", "--version")
            .action("store_true")
            .help("Print version information and exit");
        cli.add(&Options::program_args, "args")
            .nargs('*')
            .help("Arguments for the program (after --)");
        cli.parser().epilog(
            "Examples:\n"
            "  cora run\n"
            "  cora run --bin cli\n"
            "  cora run -p app --bin cli -- --some-flag value\n"
            "  cora run --release --features fast\n"
            "  cora run --env-file .env --with testing --group dev\n"
            "  cora run --offline --locked --no-sync");
    }

    static int run(const Options& options, Env& env) {
        if (options.version) {
            env.out << driver_version() << '\n';
            return 0;
        }

        // Resolve implicit flags early so every validation and display path
        // observes the same effective configuration.
        bool locked = options.locked;
        bool offline = options.offline;
        if (options.frozen) {
            locked = true;
            offline = true;
        }

        if (options.jobs < 0 || options.jobs > 4096) {
            env.err << "error: invalid job count '" << options.jobs << "'\n";
            return 2;
        }

        int target_selectors = 0;
        for (const bool selected :
             {!options.bin.empty(), !options.example.empty(),
              !options.test.empty(), !options.bench.empty(), options.lib,
              !options.module.empty()}) {
            if (selected) {
                ++target_selectors;
            }
        }
        if (target_selectors > 1) {
            env.err << "error: only one target selection option may be used "
                       "at a time\n";
            return 2;
        }
        if (options.no_project && !options.project.empty()) {
            env.err << "error: '--project' cannot be used with "
                       "'--no-project'\n";
            return 2;
        }
        if (options.no_env_file && !options.env_files.empty()) {
            env.err << "error: '--env-file' cannot be used with "
                       "'--no-env-file'\n";
            return 2;
        }
        if (options.dev && options.no_dev) {
            env.err << "error: '--dev' cannot be used with '--no-dev'\n";
            return 2;
        }
        if (options.release && !options.profile.empty() &&
            options.profile != "release") {
            env.err << "error: '--release' cannot be used with '--profile "
                   << options.profile << "'\n";
            return 2;
        }

        std::vector<std::string> features;
        run_detail::appendSplit(features, options.features);
        std::sort(features.begin(), features.end());
        features.erase(std::unique(features.begin(), features.end()),
                       features.end());

        std::vector<std::string> extras;
        run_detail::appendSplit(extras, options.extras);
        extras.erase(std::unique(extras.begin(), extras.end()), extras.end());

        const std::string profile =
            run_detail::profileName(options.profile, options.release);

        if (options.show_settings) {
            env.out << "profile = \"" << profile << "\"\n"
                    << "release = "
                    << (profile == "release" ? "true" : "false") << '\n'
                    << "package = \"" << options.package << "\"\n"
                    << "bin = \"" << options.bin << "\"\n"
                    << "example = \"" << options.example << "\"\n"
                    << "test = \"" << options.test << "\"\n"
                    << "bench = \"" << options.bench << "\"\n"
                    << "lib = " << (options.lib ? "true" : "false") << '\n'
                    << "module = \"" << options.module << "\"\n"
                    << "project = \"" << options.project << "\"\n"
                    << "no-project = "
                    << (options.no_project ? "true" : "false") << '\n'
                    << "manifest-path = \"" << options.manifest_path
                    << "\"\n"
                    << "target = \""
                    << (options.target.empty() ? "host" : options.target)
                    << "\"\n"
                    << "jobs = " << options.jobs << '\n'
                    << "features = "
                    << run_detail::bracketList(features) << '\n'
                    << "all-features = "
                    << (options.all_features ? "true" : "false") << '\n'
                    << "no-default-features = "
                    << (options.no_default_features ? "true" : "false")
                    << '\n'
                    << "no-build = "
                    << (options.no_build ? "true" : "false") << '\n'
                    << "no-sync = "
                    << (options.no_sync ? "true" : "false") << '\n'
                    << "locked = " << (locked ? "true" : "false") << '\n'
                    << "offline = " << (offline ? "true" : "false") << '\n'
                    << "frozen = " << (options.frozen ? "true" : "false")
                    << '\n'
                    << "no-cache = "
                    << (options.no_cache ? "true" : "false") << '\n'
                    << "isolated = "
                    << (options.isolated ? "true" : "false") << '\n'
                    << "env-file = "
                    << run_detail::bracketList(options.env_files) << '\n'
                    << "with = " << run_detail::bracketList(options.with)
                    << '\n'
                    << "groups = "
                    << run_detail::bracketList(options.groups) << '\n'
                    << "extras = " << run_detail::bracketList(extras) << '\n'
                    << "program-args = "
                    << run_detail::bracketList(options.program_args) << '\n';
            return 0;
        }

        if (env.verbosity > 0 && !env.quiet) {
            env.out << "     Building " << profile;
            if (options.jobs > 0) {
                env.out << " jobs=" << options.jobs;
            }
            if (!options.target.empty()) {
                env.out << " target=" << options.target;
            }
            if (options.no_build) {
                env.out << " (skipped)";
            }
            env.out << '\n';
            if (!features.empty() || options.all_features ||
                options.no_default_features) {
                env.out << "     Features " << run_detail::bracketList(features);
                if (options.all_features) {
                    env.out << " all";
                }
                if (options.no_default_features) {
                    env.out << " no-default";
                }
                env.out << '\n';
            }
            if (!options.env_files.empty()) {
                env.out << "     Environment "
                        << run_detail::bracketList(options.env_files) << '\n';
            }
            if (!options.with.empty() || !options.groups.empty() ||
                !extras.empty()) {
                env.out << "     Dependencies with="
                        << run_detail::bracketList(options.with)
                        << " groups="
                        << run_detail::bracketList(options.groups)
                        << " extras=" << run_detail::bracketList(extras)
                        << '\n';
            }
            if (locked || offline || options.no_sync || options.no_cache) {
                env.out << "     Network";
                if (locked) {
                    env.out << " locked";
                }
                if (offline) {
                    env.out << " offline";
                }
                if (options.no_sync) {
                    env.out << " no-sync";
                }
                if (options.no_cache) {
                    env.out << " no-cache";
                }
                env.out << '\n';
            }
            if (options.timings) {
                env.out << "     Timings enabled\n";
            }
        }

        if (!env.quiet) {
            env.out << "     Running " << profile;
            if (!options.package.empty()) {
                env.out << " package=" << options.package;
            }
            if (!options.bin.empty()) {
                env.out << " bin=" << options.bin;
            }
            if (!options.example.empty()) {
                env.out << " example=" << options.example;
            }
            if (!options.test.empty()) {
                env.out << " test=" << options.test;
            }
            if (!options.bench.empty()) {
                env.out << " bench=" << options.bench;
            }
            if (options.lib) {
                env.out << " lib";
            }
            if (!options.module.empty()) {
                env.out << " module=" << options.module;
            }
            if (!options.target.empty()) {
                env.out << " target=" << options.target;
            }
            if (!features.empty()) {
                env.out << " features=" << run_detail::join(features);
            }
            if (options.dry_run) {
                env.out << " dry-run=true";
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
