# Driver, session, and build planning

> Status: **Partial**. The C++ driver handles current compile, format, and vet
> workflows. The manifest, query-backed build graph, package manager, watch
> mode, and session services are the target design described here.

The toolchain is one program with one manifest format. The `cora` executable
does not shell out to a second build system for the default build. It loads the
manifest, plans a build DAG, runs it through the session, and publishes
artifacts.

## Layers

| Layer | Responsibility | Must not do |
| --- | --- | --- |
| `Driver` | Parse CLI, load manifest, create a `Session`, map results to exit code | Own compiler state across commands |
| `Session` | Long-lived services: sources, event bus, cache, query engine, scheduler, registries, diagnostics | Interpret command-specific flags |
| `BuildPlanner` | Expand packages, targets, profiles, features, and backends into `BuildUnit`s | Execute stages |
| `BuildScriptRunner` | Evaluate a deterministic `build.cora` into plan extensions | Bypass the manifest or write outputs directly |
| `BuildGraph` | Dependency DAG of tasks and units | Publish artifacts |
| `Scheduler` | Run ready tasks, deduplicate in-flight work, cancel stale epochs | Change stage semantics |
| `Stage services` | Lex, parse, lower, analyze, emit, link | Decide what to compile |
| `TestRunner` | Build test targets with the normal pipeline, execute them, report results | Use a separate compiler or cache |
| `BenchmarkRunner` | Build benchmark targets with the normal pipeline, measure and report | Run during an ordinary test or build |
| `FuzzRunner` | Run seed regression and explicit coverage-guided campaigns | Run mutation during an ordinary test or build |
| `PackageManager` | Resolve, fetch, verify, lock, vendor, and publish packages | Compile code or write build outputs |

The driver is a thin adapter. It is valid to embed a `Session` in an IDE, a test
runner, or a language server without going through the command line. Test,
benchmark, and package workflows use the same session, target registry, cache,
and publisher as `cora build`; they are not separate toolchains.

## Manifest: `cora.toml`

The manifest is declarative and content-hashed. The lockfile pins the resolved
dependency graph. A build that ignores the lockfile is explicit (`--locked`,
`--frozen`, `--update`).

Proposed top-level sections:

```toml
[package]
name = "garden"
version = "0.1.0"
edition = "2026"
license = "Apache-2.0"
publish = true
repository = "https://example.invalid/cora/registry"

[workspace]
members = ["packages/*"]
exclude = ["examples/legacy"]

[dependencies]
garden-core = { path = "packages/core", version = "0.1" }
libc = { version = "0.2", default-features = false }

[dev-dependencies]
test-support = { version = "1.4" }

[build-dependencies]
codegen = { version = "0.3" }

[profile.dev]
opt-level = 0
debug = true
incremental = true

[profile.release]
opt-level = 3
lto = "thin"
panic = "abort"

[profile.test]
inherits = "dev"
debug-assertions = true
overflow-checks = true

[profile.bench]
inherits = "release"
debug = true
lto = "thin"

[profile.fuzz]
inherits = "test"
opt-level = 1
debug = true
coverage = "fuzz"

[[target]]
triple = "x86_64-unknown-linux-gnu"
backend = "llvm"

[[target]]
triple = "wasm32-wasi"
backend = "wasm"

[[test]]
name = "integration"
path = "test/integration.cora"
harness = "builtin"
tags = ["integration", "fast"]

[[bench]]
name = "startup"
path = "benches/startup.cora"
tags = ["bench", "startup"]

[[fuzz]]
name = "parser"
path = "test/parser.cora"
tags = ["fuzz", "parser"]
corpus = ["testdata/fuzz/parser"]

[interop.c]
enabled = true
include = ["include", "/usr/include"]
defines = ["_GNU_SOURCE=1"]
parser = "builtin"

[build]
dir = ".cora-build"
script = "build.cora"          # optional; omit for a manifest-only build

[cache]
dir = ".cora-cache"
remote = false
verify = "full"
```

The exact schema is versioned. Unknown keys are errors in strict mode and
warnings otherwise, so a typo cannot silently disable a target or a cache
policy. A project may omit `[build]`, `[[test]]`, `[[bench]]`, and `[[fuzz]]`
and use the conventional `build.cora`, `test/` or `tests/`, `benches/`, and
`*_test.cora` discovery rules.

Important manifest structs:

- `Manifest` -- package metadata, workspace, dependencies, profiles, targets,
  interop, build, cache, test/bench targets, package policy, lints.
- `Workspace` -- member packages and the virtual workspace root.
- `PackageSpec` -- package name, version, edition, source root, features,
  publish policy, repository metadata.
- `Profile` -- optimization, debug info, LTO, panic strategy, incremental,
  sanitizers, coverage.
- `DependencySpec` -- path/registry/git source, version requirement, features,
  optional/default flags, dev/build kind.
- `TargetSpec` -- triple, backend list, features, sysroot, C include paths,
  linker, artifact kind.
- `BuildSpec` -- build root, optional build script, generated-source policy.
- `TestSpec` -- test target name, paths, harness, runner, tags, hermetic flag.
- `BenchSpec` -- benchmark target name, paths, harness, tags, baseline policy.
- `FuzzSpec` -- fuzz target name, paths, tags, corpus roots, seed policy.
- `BuildMatrix` -- expanded `(package, target, profile, backend)` combinations.

`cora.lock` records resolved package versions, source digests, dependency
features, and the compiler/toolchain version used to produce it. A lockfile
change is an input to every stage that consumes the dependency graph.

## `Session`

The session owns every long-lived service. It is created once per process and
can serve multiple builds, which is what makes watch mode fast.

```cpp
// Target design, C++17.
struct SessionConfig {
    std::filesystem::path workspace_root;
    std::filesystem::path cache_root;   // default: <workspace>/.cora-cache
    std::filesystem::path build_root;   // default: <workspace>/.cora-build
    std::optional<std::filesystem::path> build_script; // default: build.cora
    CachePolicy cache_policy = CachePolicy::Enabled;
    std::size_t worker_threads = std::thread::hardware_concurrency();
    bool watch = false;
    bool deterministic = true;
    bool allow_dependency_build_scripts = false;
    DiagnosticOptions diagnostics;
};

class Session final {
public:
    Session(SessionConfig config, Manifest manifest, EventBus &events);

    BuildResult build(const BuildRequest &request);
    CheckResult check(const BuildRequest &request);
    void cancel(BuildEpoch epoch);
    void watch(const WatchOptions &options);
    const BuildIndex &index() const;

private:
    SessionConfig config_;
    Manifest manifest_;
    SourceManager sources_;
    EventBus &events_;
    ContentAddressedStorage cas_;
    QueryEngine queries_;
    TargetRegistry targets_;
    BackendRegistry backends_;
    DiagnosticEngine diagnostics_;
    Scheduler scheduler_;
    BuildIndex index_;
    BuildEpoch current_epoch_;
};
```

Session invariants:

- Services are constructed once and shared by every worker.
- `SourceManager`, `DiagnosticEngine`, CAS, and query database are thread-safe.
- A build has a unique `BuildEpoch`. Events and task results from an older epoch
  are discarded.
- The session never mutates a published artifact. It publishes new content and
  updates an index atomically.
- A session can be dumped and replayed from its event log for debugging.

## Build request and plan

```cpp
struct BuildRequest {
    std::vector<TargetSpec> targets;      // empty = host or manifest default
    std::vector<BackendId> backends;      // empty = target default
    std::vector<PackageId> packages;      // empty = workspace default members
    Profile profile;
    ArtifactKind kind = ArtifactKind::Executable;
    std::vector<std::string> features;
    bool check_only = false;
    bool emit_only = false;
    std::optional<std::filesystem::path> output;
};

struct BuildUnit {
    BuildUnitId id;
    PackageId package;
    ModuleId module;                      // source file or C import unit
    TargetTriple target;
    ProfileId profile;
    BackendId backend;
    FeatureSet features;
    TargetScope scope;                    // independent, cfg, data-model, abi
    UnitKey key;                          // canonical content key for this unit
};

struct BuildPlan {
    BuildId id;
    BuildMatrix matrix;
    std::vector<BuildUnit> units;
    std::vector<LinkUnit> link_units;
    std::vector<Task> tasks;
    std::vector<Diagnostic> planning_diagnostics;
};
```

Planning steps:

1. Resolve the workspace and package graph from `cora.toml` and `cora.lock`.
2. Expand the target matrix. If no target is given, use the host triple or the
   manifest default.
3. Expand profiles and feature sets. Features are additive and canonicalized in
   sorted order.
4. Resolve backends per target. Validate that each backend supports the target,
   artifact kind, and requested features.
5. Evaluate `build.cora` when present and merge its plan extensions. The script
   cannot add dependencies or write outputs.
6. Discover source roots and module entry points, including generated sources.
7. Build `BuildUnit`s. Deduplicate units whose `UnitKey` is identical.
8. Build link units from crate types, artifact kinds, and dependency edges.
9. Create the task DAG. Stages are appended lazily as dependencies are
   discovered, but the task graph never contains a cycle.
10. Probe the build index for a matching previous plan. If all inputs match, the
    plan can short-circuit to completed.
11. Emit `build.planned` with unit counts, target matrix, and estimated cache
    hits.

## CLI surface

The command line is stable; flags are inputs to the `BuildRequest` and to the
cache key. Every flag that changes semantics must be canonicalized.

The `Cora` CMake target is a shared library. The `cora`, `cora-fmt`,
`cora-vet`, and future first-party tools link to that library and are emitted
beside it in the build/install `bin` directory. This keeps command behavior in
one implementation and lets external tools embed the same public compiler API.
The installed public headers are provided under `include/Cora`.

The driver handles built-in commands directly, except commands intentionally
owned by a sibling first-party executable. `cora vet ARGS...` invokes
`cora-vet ARGS...`. For an otherwise unknown command `NAME`, it looks only for
`cora-NAME` beside the running `cora` executable and forwards the remaining
arguments as an argv vector (never through a shell). Missing tools are reported
as unknown commands. An existing path remains eligible as a source/project
input, and options such as `--emit` are parsed by `cora` itself.

## Query-based compilation

The driver translates parsed arguments and discovered project state into a
canonical `BuildRequest`; it does not own mutable compiler state. Compilation
is modeled as queries over immutable inputs: source snapshots and the resolved
manifest/lockfile feed module discovery, frontend artifacts, semantic
interfaces, backend units, and linking. Query keys include the content digests
and semantic options of their inputs. Repeated requests reuse verified
artifacts, while edits invalidate only dependent queries. The task graph and
session/cache contracts are described in [`pipeline.md`](pipeline.md) and
[`cache.md`](cache.md).

```text
cora build [paths] [--target TRIPLE]... [--backend NAME]... [--profile NAME]
           [--release] [--features LIST] [--no-default-features]
           [--emit KIND] [--out-dir DIR] [--cache-dir DIR] [--build-dir DIR]
           [--build-script PATH] [--cache=on|off|readonly]
           [--cache-verify=fast|full] [--locked|--frozen] [--jobs N]
           [--watch] [--timings]
cora check [paths] [same build options]
cora run [paths] [-- ARGS...]
cora test [paths] [--filter REGEX] [--skip REGEX] [--tag EXPR]...
          [--list] [--no-run] [--nocapture] [--exact]
          [--test-threads N] [--timeout MS] [--format human|json|junit]
          [--fail-if-no-tests] [--bench] [--benchtime DURATION]
          [--count N] [--benchmem] [--warmup MS] [--baseline PATH]
          [--save-baseline PATH] [--fail-on-regression PCT]
          [--fuzz PATTERN] [--fuzztime DURATION] [--fuzz-workers N]
          [--minimize] [--require-coverage]
          [--seed N] [--corpus DIR] [--runner COMMAND]
          [--cache-test-results] [--shard INDEX/COUNT]
          [--target TRIPLE] [--profile NAME] [--jobs N]
cora bench [paths] [--filter REGEX] [--tag EXPR]... [--baseline PATH]
           [--save-baseline PATH] [--warmup MS] [--count N]
           [--benchtime DURATION] [--benchmem] [--seed N]
           [--fail-on-regression PCT] [--runner COMMAND]
           [--target TRIPLE] [--profile NAME] [--jobs N]
cora fmt [paths] [--check]
cora doc [paths] [--out-dir DIR]
cora package [--list] [--verify]
cora clean [--all]
cora cache stats|verify|gc|clean|export|import
cora pkg init [PATH] [--lib|--bin]
cora pkg add SPEC [--dev] [--optional] [--features LIST]
cora pkg remove NAME
cora pkg update [NAME]
cora pkg fetch [--locked|--frozen|--offline]
cora pkg tree
cora pkg build [BUILD OPTIONS]
cora new PATH [--lib|--bin]
cora init [--lib|--bin]
cora add SPEC [--dev] [--optional] [--features LIST]
cora remove NAME
cora update [NAME]
cora fetch [--locked|--frozen|--offline]
cora tree
cora vendor
cora publish [--dry-run]
cora search QUERY
cora yank NAME@VERSION
cora targets [--list|--explain TRIPLE]
cora backends [--list|--explain NAME]
cora explain KEY
```

`cora test`, `cora bench`, and the package-manager commands accept the same
cache/build/target options as `cora build`. `cora clean` removes only owned
`.cora-build` outputs; `cora clean --all` also removes `.cora-cache`.

`--emit` values: `tokens`, `ast`, `cir`, `air`, `mir`, `llvm-ir`, `llvm-bc`,
`wasm`, `wat`, `c`, `obj`, `asm`, `dep-info`, `stats`. Multiple `--emit` values
can be requested in one build.

Multi-target example:

```sh
cora build --target x86_64-unknown-linux-gnu \
           --backend llvm \
           --target x86_64-pc-windows-msvc \
           --backend c \
           --target wasm32-wasi \
           --backend wasm
```

The planner creates one DAG with shared frontend work and per-target backend
work. Outputs go to distinct directories, so no artifact can overwrite another
target's output.

## Output layout

The build root is `.cora-build/` at the workspace root. The cache root is
`.cora-cache/`; it is not nested inside the build tree. Both are relocatable and
ignored by version control. See [`structure.md`](structure.md) for the full
contract.

```text
.cora-build/
  <triple>/
    <profile>/
      bin/                     # executables
      lib/                     # static/shared libraries
      wasm/                    # wasm modules and WAT
      c/                       # generated C sources
      include/                 # generated public headers, if requested
      doc/                     # generated documentation
      generated/               # build-script generated sources and data
      obj/<backend>/           # object and intermediate artifacts
      dep/                     # dep-info
      manifest/                # build.json, build.sha256, plan.json
  package/                     # reproducible package archives
  reports/
    test/                      # test results and logs
    bench/                     # benchmark results and baselines
  logs/                        # event and tool logs for recent builds
  journal/                     # crash-recovery journal
  tmp/                         # same-filesystem temporary files
  lock                         # build-root lock
  owned.json                   # files owned by the build

.cora-cache/
  v1/
    cas/                       # content-addressed bytes for every stage
    actions/                   # StageKey -> ActionRecord
    manifests/                 # content digest -> ArtifactManifest
    index/                     # persistent unit/plan index
    packages/                  # package archives and unpacked sources
    ...
```

`cora clean` removes `.cora-build` outputs it owns. `cora cache clean` removes
`.cora-cache`. `cora clean --all` removes both. Deleting `.cora-build` never
deletes the cache, and deleting `.cora-cache` never deletes a published output.

Path remapping is applied before hashing emitted debug paths and generated C
`#line` directives so two checkouts at different absolute paths produce the same
bytes.

## Builtin modules and sysroot

The toolchain ships compiler-owned modules in `builtin/` and the Cora-written
standard library in `lib/`. Both are installed into the target sysroot and are
resolved before workspace, path, git, or registry packages. They are not
dependencies in `cora.lock`; their version is the compiler version.

| Module family | Source | Available to |
| --- | --- | --- |
| Prelude and intrinsics | `builtin/prelude/` | Every crate |
| Core library | `lib/core/` | Every crate, including `#![no_std]` |
| Hosted standard library | `lib/cora/` | Hosted crates |
| C ABI and libc shims | `builtin/libc/` | Crates using C interop |
| Runtime and startup | `builtin/rt/` | Link units |
| Build API | `builtin/build/` | `build.cora` only |
| Test, benchmark, and fuzz runtimes | `builtin/test/`, `builtin/bench/`, `builtin/fuzz/` | Test, benchmark, and fuzz targets |

A project cannot shadow a builtin module with a dependency of the same name.
`--sysroot` selects an alternate toolchain sysroot for cross compilation or
testing, and the sysroot digest is part of every affected cache key. See
[`structure.md`](structure.md#builtins) for the directory contract.

## Build scripts: `build.cora`

`cora.toml` is sufficient for ordinary packages. A project adds `build.cora`
only for generated sources, custom tools, asset pipelines, platform-specific
target selection, documentation, or packaging steps that are clearer as code.
The build script is a Cora program evaluated by `BuildScriptRunner` in the
`configure` stage; it returns plan extensions and never writes final outputs.

```cora
import "cora::build";

pub func build(b: *Build) void {
    const generated := b.add_generated_source(.{
        .name = "version",
        .output = "version.cora",
        .run = b.add_system_command(.{
            .program = "tools/gen_version",
            .inputs = ["VERSION"],
            .outputs = ["version.cora"],
        }),
    });

    const app := b.add_executable(.{
        .name = "garden",
        .root = "src/main.cora",
        .depends_on = generated,
    });

    b.install_artifact(app);
}
```

Rules:

1. The build script is optional; if absent, targets come from `cora.toml` and
   convention.
2. The script may add targets and steps but cannot add dependencies. Dependency
   resolution remains in `cora.toml` and `cora.lock`, so `cora pkg add` (or its
   top-level alias) is still the only way to change the resolved graph.
3. Every action declares its inputs and outputs. Undeclared reads, writes,
   network access, wall-clock time, randomness, and environment access are
   errors in deterministic mode.
4. The script runs with a host toolchain and a restricted `cora::build` API. It
   is compiled and cached like any other Cora program. Generated outputs are
   logical paths resolved under
   `.cora-build/<target-triple>/<profile>/generated/`, never under a source
   directory.
5. The `BuildScript` cache key includes the script digest, build API version,
   host compiler, manifest/lockfile digests, target matrix, and declared
   environment. A hit restores the plan without executing user code.
6. A build-script failure is a configure error (exit 2). It must not leave a
   partially updated build tree.
7. Registry dependencies' build scripts are denied by default. Enabling one is
   an explicit workspace or CLI policy and is recorded in the build manifest.

The compiler repository's own top-level `build.cora` is the target developer
entry point for Cora libraries, tests, benchmarks, docs, and release packaging.
CMake remains the C++ bootstrap until the compiler can build itself; the build
script may invoke the bootstrap as a declared step.

## Testing

Tests use the same compiler, target registry, cache, and publisher as a normal
build. Discovery is Go style and happens at build time from the AST; see
[`testing.md`](testing.md) for the complete ABI and runtime contract.

- `test/` (and the compatibility alias `tests/`) contains integration modules;
  each file is a target unless the manifest groups files explicitly.
- `*_test.cora` beside production sources contains unit tests. Production
  sources used by a unit suite are compiled with `cfg(test)` true.
- Test-like functions are named `test`, `test_*`, `bench`, `bench_*`,
  `test_bench`, `test_bench_*`, `fuzz`, `fuzz_*`, `test_fuzz`, or
  `test_fuzz_*`. Test, benchmark, and fuzz entries may live in the same file,
  as in the reference `test/calc.cora`.
- Every discovered entry lowers to a target-independent CIR wrapper with the
  exact `extern "C"` signature `uint32_t cora_test_<id>(void)`. C, LLVM, wasm,
  and custom backends emit that wrapper and the generated table without
  reinterpreting source conventions.
- Filters are Go-style slash-separated regular expressions; `--tag` selects by
  automatic, source, and manifest tags; `--shard` provides stable CI splitting.
- Fixtures live in `test/fixtures/` (or the `tests/fixtures/` alias) or
  `testdata/` and are declared inputs.
- The builtin harness runs in deterministic order and recovers from a crashing
  test by restarting the remaining selection. `harness = "none"` supports
  `no_std`, kernel, and custom runners.
- Test binaries use the `test` profile by default: debug assertions and
  overflow checks on, optimization inherited from `dev`.
- `cora test` writes results to `.cora-build/reports/test/` and exits non-zero
  if any test fails.

```toml
[[test]]
name = "integration"
path = "test/integration.cora"
harness = "builtin"
tags = ["integration", "fast"]

[[test]]
name = "freestanding"
path = "test/freestanding.cora"
harness = "none"
runner = "qemu-system-arm"
```

Compiling and linking test binaries is cached normally. Executing tests is not
cached by default because tests can have side effects. A target marked
`hermetic = true` may opt into result caching with `--cache-test-results`.

`cora test --no-run` builds without executing; `cora test --list` lists entries
from `TestIndex` without code generation, parsing changed files when needed to
refresh the index. `cora test --filter`, `--skip`, `--tag`, and `--exact` select
names and tags. Tests are target-aware: cross-target tests require a configured
runner or emulator, and a missing runner is a diagnostic, never a silent host
execution.

## Benchmarking

Benchmarks are part of the same discovery and ABI model:

- Benchmark functions are named `bench`, `bench_*`, `test_bench`, or
  `test_bench_*` and may live in test modules beside ordinary tests. Standalone
  sources live in `benches/`; `[[bench]]` entries override convention.
- `[profile.bench]` inherits release optimization and enables debug info.
- The builtin harness calibrates `B.N`, supports warmup, sample count,
  iteration count, allocation reporting, custom metrics, and a deterministic
  seed.
- Results include wall time, CPU time, allocations where instrumented, and a
  stable environment record, and are written to `.cora-build/reports/bench/`.
- `cora test --bench` and `cora bench` never run during an ordinary `cora test`
  or build. CI runs them in a dedicated job.
- A baseline is an explicit file; regression failure requires
  `--fail-on-regression` and a stated tolerance.

Benchmark execution results are not cache entries. The benchmark binary itself
is compiled and cached like any other artifact.

## Fuzzing

Fuzz targets are named `fuzz`, `fuzz_*`, `test_fuzz`, or `test_fuzz_*` and use
`*test::F`.

- A normal `cora test` executes every registered seed as a regression subtest;
  it does not mutate inputs.
- `cora test --fuzz PATTERN` runs the coverage-guided mutator for the selected
  targets. The default duration is 10 seconds and `--seed` makes mutation
  deterministic. An explicit campaign builds with `[profile.fuzz]` unless
  `--profile` overrides it; normal seed regression uses `[profile.test]`.
- Coverage uses the backend-neutral `cora_fuzz_cov_hit(uint32_t)` callback.
  Backends without coverage support may run mutation-only fuzzing; requesting
  `--require-coverage` turns the missing capability into an error.
- Interesting inputs are stored under `testdata/fuzz/<target>/`; crashes become
  content-addressed reproducers and are minimized before reporting.
- Fuzz workers run in separate processes so a trap or timeout does not stop the
  campaign.

## Package manager

The package manager is part of the `cora` driver. It resolves, fetches, verifies,
locks, vendors, and publishes packages; it never compiles code or writes build
outputs.

Commands:

```text
cora pkg init [PATH] [--lib|--bin]
cora pkg add SPEC [--dev] [--optional] [--features LIST]
cora pkg remove NAME
cora pkg update [NAME]
cora pkg fetch [--locked|--frozen|--offline]
cora pkg tree
cora pkg build [BUILD OPTIONS]
cora pkg vendor

# Existing top-level spellings may remain aliases during migration:
cora new PATH [--lib|--bin]
cora init [--lib|--bin]
cora add SPEC [--dev] [--optional] [--features LIST]
cora remove NAME
cora update [NAME]
cora fetch [--locked|--frozen|--offline]
cora tree
cora vendor
cora package [--list|--verify]
cora publish [--dry-run]
cora search QUERY
cora yank NAME@VERSION
```

`cora pkg build` is an alias for the integrated `cora build` workflow, not a
package archive command. Both use the same resolver, build planner, cache,
build-script runner, scheduler, and publisher. Archive creation and publishing
remain separate package operations.

Resolution rules:

1. Reuse locked versions when they still satisfy all constraints; otherwise
   choose the highest compatible versions deterministically. Prefer a shared
   version when possible, but permit multiple versions when requirements
   conflict. Diagnostics show the full requirement chain.
2. Record package identity, version, source revision/digest, dependency edges,
   selected features, and resolver/lock format versions in `cora.lock`.
3. Registry archives require a verified checksum; git dependencies pin a
   revision; path dependencies are local and their content digests participate
   in build keys.
4. `--locked` rejects lockfile changes; `--frozen` also forbids network access;
   `--offline` uses only cached and local sources.
5. `vendor/` is an explicit, checksum-verified source mirror and is never
   written implicitly.
6. Registry dependencies' `build.cora` scripts are denied unless workspace
   policy explicitly allows them.
7. `cora package` builds a reproducible distribution archive from verified
   outputs; `cora publish` uploads that archive. Neither recompiles.

Package archives contain source, `cora.toml`, optional `build.cora`, tests,
benches, README, and license. They exclude `cora.lock`, `.cora-cache`,
`.cora-build`, and generated files. The registry index stores the archive
digest; the lockfile pins it.

See [`packages.md`](packages.md) for the package identity model, feature
resolution, source-provider boundary, lockfile contract, and `build.cora`
orchestration design.

## Watch mode

Watch mode is an event-source front end, not a separate compiler:

1. The watcher watches source roots, `cora.toml`, `cora.lock`, `build.cora`, C
   include roots, and dependency metadata. It never watches `.cora-cache/` or
   `.cora-build/`.
2. File events are debounced into a `WatchBatch` with a stable sequence.
3. The session computes the changed `FileID`s and source digests.
4. The query engine marks affected keys dirty and propagates invalidation.
5. A new `BuildEpoch` starts. In-flight tasks from the previous epoch are
   cancelled cooperatively.
6. Only dirty units are scheduled. Unchanged interface digests cut off
   dependents.
7. Diagnostics for the new epoch replace the previous optimistic diagnostics.
   The editor/LSP receives `build.started`, `diagnostic.reported`, and
   `build.finished` events in order.

Watch mode must never reuse a stale artifact without rechecking the changed
file's digest. A watcher overflow or an unsupported filesystem triggers a full
rescan, not a best-effort incremental guess.

## Exit codes

| Code | Meaning |
| --- | --- |
| 0 | Success, including a successful no-op build. |
| 1 | Compilation, analysis, or link error. |
| 2 | Command-line or manifest error. |
| 3 | Cache or I/O error that prevents a correct build. |
| 4 | Internal compiler error or verifier failure. |
| 130 | Interrupted by the user. |

## Determinism and cancellation

- The planner sorts packages, units, targets, and features canonically.
- The scheduler never lets completion order affect the final artifact order.
- Cancelling a build does not delete a previous valid artifact.
- A task that is cancelled before publishing leaves only a temp file, which is
  removed by the CAS janitor.
- Build statistics (wall time, cache hits, task counts) are recorded outside
  the artifact so they cannot affect reproducibility.

## Files

| File | Role | Status |
| --- | --- | --- |
| `include/cora/Driver/Driver.h` | CLI adapter | Present (stub) |
| `src/cora/Driver/Driver.cpp` | CLI implementation | Present (stub) |
| `include/cora/Driver/Session.h` | Session services | Placeholder |
| `include/cora/Driver/SessionConfig.h` | Cache/build roots and session options | Proposed |
| `include/cora/Driver/BuildPlan.h` | Request, plan, unit, matrix | Proposed |
| `include/cora/Driver/Manifest.h` | Manifest model and parser | Proposed |
| `include/cora/Driver/Lockfile.h` | Lockfile model and validation | Proposed |
| `include/cora/Driver/BuildScript.h` | `build.cora` plan extensions | Proposed |
| `src/cora/Driver/Session.cpp` | Session lifecycle | Proposed |
| `src/cora/Driver/BuildPlanner.cpp` | Matrix expansion and plan | Proposed |
| `src/cora/Driver/BuildScript.cpp` | Deterministic build-script runner | Proposed |
| `src/cora/Driver/Watch.cpp` | File watcher and batch events | Proposed |
| `include/cora/Test/TestDiscovery.h` | AST test collection and `TestIndex` | Proposed |
| `include/cora/Test/TestManifest.h` | CIR test entries, tags, and canonical ids | Proposed |
| `include/cora/Test/TestHarness.h` | Generated table/harness contract | Proposed |
| `include/cora/Test/TestRunner.h` | Built-in test harness/runner | Proposed |
| `src/cora/Test/TestDiscovery.cpp` | File classification and AST collection | Proposed |
| `src/cora/Test/TestLowering.cpp` | CIR wrappers and test entries | Proposed |
| `src/cora/Test/TestHarness.cpp` | Sorted table and harness CIR generation | Proposed |
| `src/cora/Test/TestRunner.cpp` | Test discovery and execution | Proposed |
| `include/cora/Bench/BenchmarkRunner.h` | Built-in benchmark harness | Proposed |
| `src/cora/Bench/BenchmarkRunner.cpp` | Calibration and benchmark reports | Proposed |
| `include/cora/Fuzz/FuzzRunner.h` | Seed corpus and coverage-guided fuzzing | Proposed |
| `src/cora/Fuzz/FuzzRunner.cpp` | Fuzz campaign, corpus, and minimization | Proposed |
| `include/cora/Package/PackageManager.h` | Resolve/fetch/lock/vendor | Proposed |
| `include/cora/Package/Registry.h` | Registry index/client | Proposed |
| `src/cora/Package/PackageManager.cpp` | Package manager implementation | Proposed |
| `src/cora/Package/Registry.cpp` | Registry implementation | Proposed |
| `builtin/` | Prelude, harnesses, runtime, build API, libc shims | Proposed |
| `lib/core/`, `lib/cora/` | Cora standard library | Present |
| `build.cora` | Cora-level developer build entry point | Proposed |
| `tests/projects/` | End-to-end Cora projects | Proposed |
| `benchmarks/` | Compiler and language benchmarks | Proposed |
| `tools/cora/main.cpp` | Process entry point | Present |
| `design/cora.toml` | Design sample manifest | Present |
| `design/structure.md` | Repository and project layout | Present |

See [`events.md`](events.md), [`cache.md`](cache.md), and
[`incremental.md`](incremental.md) for the services the session hosts.
