# Driver, session, and build planning

> Status: **Partial**. `cora::driver::Driver` exists as a stub. The manifest,
> build graph, watch mode, and session services are the target design described
> here.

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
| `BuildGraph` | Dependency DAG of tasks and units | Publish artifacts |
| `Scheduler` | Run ready tasks, deduplicate in-flight work, cancel stale epochs | Change stage semantics |
| `Stage services` | Lex, parse, lower, analyze, emit, link | Decide what to compile |

The driver is a thin adapter. It is valid to embed a `Session` in an IDE, a test
runner, or a language server without going through the command line.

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

[workspace]
members = ["crates/*"]
exclude = ["examples/legacy"]

[dependencies]
garden-core = { path = "crates/core", version = "0.1" }
libc = { version = "0.2", default-features = false }

[profile.dev]
opt-level = 0
debug = true
incremental = true

[profile.release]
opt-level = 3
lto = "thin"
panic = "abort"

[[target]]
triple = "x86_64-unknown-linux-gnu"
backend = "llvm"

[[target]]
triple = "wasm32-wasi"
backend = "wasm"

[interop.c]
enabled = true
include = ["include", "/usr/include"]
defines = ["_GNU_SOURCE=1"]
parser = "builtin"

[cache]
dir = ".cora/cache"
remote = false
verify = "full"
```

The exact schema is versioned. Unknown keys are errors in strict mode and
warnings otherwise, so a typo cannot silently disable a target or a cache
policy.

Important manifest structs:

- `Manifest` -- package metadata, workspace, dependencies, profiles, targets,
  interop, cache, lints.
- `Workspace` -- member packages and the virtual workspace root.
- `PackageSpec` -- package name, version, edition, source root, features.
- `Profile` -- optimization, debug info, LTO, panic strategy, incremental,
  sanitizers, coverage.
- `DependencySpec` -- path/registry/git source, version requirement, features,
  optional/default flags.
- `TargetSpec` -- triple, backend list, features, sysroot, C include paths,
  linker, artifact kind.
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
    std::filesystem::path cache_root;
    CachePolicy cache_policy = CachePolicy::Enabled;
    std::size_t worker_threads = std::thread::hardware_concurrency();
    bool watch = false;
    bool deterministic = true;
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
5. Discover source roots and module entry points.
6. Build `BuildUnit`s. Deduplicate units whose `UnitKey` is identical.
7. Build link units from crate types, artifact kinds, and dependency edges.
8. Create the task DAG. Stages are appended lazily as dependencies are
   discovered, but the task graph never contains a cycle.
9. Probe the build index for a matching previous plan. If all inputs match, the
   plan can short-circuit to completed.
10. Emit `build.planned` with unit counts, target matrix, and estimated cache
    hits.

## CLI surface

The command line is stable; flags are inputs to the `BuildRequest` and to the
cache key. Every flag that changes semantics must be canonicalized.

```text
cora build [paths] [--target TRIPLE]... [--backend NAME]... [--profile NAME]
           [--release] [--features LIST] [--no-default-features]
           [--emit KIND] [--out-dir DIR] [--cache-dir DIR]
           [--cache=on|off|readonly] [--cache-verify=fast|full]
           [--locked|--frozen] [--jobs N] [--watch] [--timings]
cora check [paths] [same build options]
cora run [paths] [-- ARGS...]
cora test [paths] [--filter PATTERN]
cora fmt [paths] [--check]
cora doc [paths] [--out-dir DIR]
cora package [--list] [--verify]
cora cache stats|verify|gc|clean
cora targets [--list|--explain TRIPLE]
cora backends [--list|--explain NAME]
cora explain KEY
```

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

```text
target/
  <triple>/
    <profile>/
      deps/                    # content-named object/intermediate artifacts
      build/                   # build manifests, dep-info, event logs
      bin/                     # executables
      lib/                     # static/shared libraries
      wasm/                    # wasm modules and WAT
      c/                       # generated C sources
      include/                 # generated public headers, if requested
  .cora/
    cache/                     # CAS and action records
    build-index/               # previous unit keys, interface digests, addresses
    logs/                      # event logs for recent builds
```

Path remapping is applied before hashing emitted debug paths and generated C
`#line` directives so two checkouts at different absolute paths produce the same
bytes.

## Watch mode

Watch mode is an event-source front end, not a separate compiler:

1. The watcher watches source roots, manifest, lockfile, C include roots, and
   dependency metadata.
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
| `include/cora/Driver/BuildPlan.h` | Request, plan, unit, matrix | Proposed |
| `include/cora/Driver/Manifest.h` | Manifest model and parser | Proposed |
| `include/cora/Driver/Lockfile.h` | Lockfile model and validation | Proposed |
| `src/cora/Driver/Session.cpp` | Session lifecycle | Proposed |
| `src/cora/Driver/BuildPlanner.cpp` | Matrix expansion and plan | Proposed |
| `src/cora/Driver/Watch.cpp` | File watcher and batch events | Proposed |
| `tools/cora/main.cpp` | Process entry point | Present |
| `design/cora.toml` | Design sample manifest | Present |

See [`events.md`](events.md), [`cache.md`](cache.md), and
[`incremental.md`](incremental.md) for the services the session hosts.
