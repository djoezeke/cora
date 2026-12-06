# Package management and build orchestration

> Status: **Proposed**. The manifest model and cache layout are documented, but
> package resolution, fetching, `build.cora`, and package commands are not yet
> wired into the driver.

Cora uses one integrated toolchain. `cora.toml` describes a package and its
workspace, `cora.lock` records the exact resolved graph, and optional
`build.cora` extends the build graph. Package resolution, compilation, and
linking are separate services coordinated by the driver and its session; they
are not separate build systems.

## User-facing workflow

```sh
cora pkg init [PATH] [--lib|--bin]
cora pkg add NAME [--version REQUIREMENT] [--path PATH|--git URL|--registry NAME]
cora pkg remove NAME
cora pkg update [NAME]
cora pkg fetch [--locked|--frozen|--offline]
cora pkg tree
cora pkg build [BUILD OPTIONS]
cora build [BUILD OPTIONS]
cora install [--prefix PATH]
```

- `cora pkg init` creates a manifest and conventional source layout. It must
  refuse to overwrite existing project files unless explicitly told to do so.
- `cora pkg add` edits the requested dependency section and resolves the graph.
  Manifest and lockfile updates are validated and written atomically. A bare
  name uses the configured default registry; until a registry is configured,
  the command reports that the source must be specified instead of adding an
  unresolved dependency.
- `cora pkg build` is a compatibility spelling for `cora build`; both call the
  same build planner and pipeline. Resolution, build-script evaluation,
  compilation, and linking remain independently testable stages.
- `cora install` publishes verified build outputs under the selected
  installation prefix; by default this is the target/profile output directory
  under `.cora-build/`.
- `--locked` requires the existing lockfile to be current and does not rewrite
  it. `--frozen` also disables network access. `--offline` permits cached and
  local sources only.

## Manifest model

`cora.toml` is versioned TOML. The manifest is the declarative source of truth;
unknown keys are diagnosed, never silently ignored. A package manifest may
declare a standalone package or a virtual workspace:

```toml
[package]
name = "garden"
version = "0.1.0"
edition = "2026"

[workspace]
members = ["packages/*"]
exclude = ["examples/legacy"]
default-members = ["."]
resolver = "2"

[workspace.dependencies]
garden-core = { path = "packages/core", version = "^0.1" }

[dependencies]
garden-core = { workspace = true, features = ["alloc"] }
local-tools = { path = "../local-tools" }
remote-lib = { git = "https://example.invalid/remote-lib", rev = "0123456789abcdef", optional = true }

[features]
default = ["std"]
std = ["dep:remote-lib"]
serde = ["remote-lib/serde"]

[target.'cfg(windows)'.dependencies]
win-support = { version = "^1.0" }
```

Dependency tables support `version`, `path`, `git` plus a pinned `rev` or tag,
named `registry`, requested `features`, `default-features`, `optional`, and
dependency kinds (`dependencies`, `dev-dependencies`, and
`build-dependencies`). The manifest also owns targets, profiles, compiler
features, and build/cache settings as described in
[`toolchain.md`](toolchain.md#manifest-cora-toml).

Workspace members are discovered from explicit paths/globs, canonicalized, and
validated for duplicate package identities and invalid membership. The root
may be a virtual workspace without `[package]`. Workspace-inherited dependency
entries are copied semantically (not textually) into each member's resolution
input. Package-local overrides do not mutate the root declaration.

## Dependency features and resolution

The resolver uses semantic-version requirements and a deterministic,
backtracking constraint solver. It first reuses a lockfile selection when it
still satisfies the manifest, then selects the highest compatible available
version. On failure it reports the complete dependency and version-requirement
chain. It prefers a shared version when constraints overlap, but permits
multiple versions of the same package when constraints cannot be unified.
Package identity includes name and source; each selected version is an explicit
node in the graph.

Feature activation follows Cargo-style additive package features, with a
resolver-versioned algorithm:

- The implicit `default` feature is enabled unless
  `default-features = false`.
- A feature can enable another feature, an optional dependency, or a feature on
  a dependency. Optional dependencies are not compiled unless activated.
- Dependency feature sets are additive within a resolution context. Resolver
  version 2 keeps target-specific, build-dependency, and dev-dependency feature
  contexts from accidentally enabling one another.
- Feature names and activated dependency features are canonicalized and stored
  in the lock/build plan. The compiler receives the resolved feature set as
  `cfg` inputs.
- Cycles in package dependencies are allowed only if the compiler's package
  interface rules permit them; a cycle that prevents interface construction is
  diagnosed with the cycle path.

## Cargo and Zig capability goals

Cora should provide native equivalents for Cargo's package/build workflows:
workspace member selection and inherited dependencies; library, binary, example,
test, and benchmark targets; normal/dev/build and target-conditioned
dependencies; optional dependencies and feature unification; profiles and
overrides; lockfile generation/update; locked, frozen, and offline operation;
source replacement, patches, vendoring, package verification, and publishing.
The resolver and lock format are Cora-owned, not drop-in Cargo implementations.
Rust-specific targets, `build.rs`, procedural macros, and Rust crate semantics
are not implied; Cora packages use Cora targets and the restricted `build.cora`
API instead.

The build API should cover the corresponding useful Zig build-system
capabilities: cross-target queries, named options, compile and link artifacts,
generated sources, declared system-command/run steps, install steps, and
explicit dependencies between steps. Build scripts extend the graph rather than
replacing the package resolver or compiler pipeline. Zig build source
compatibility is not a goal.

Resolution is a distinct, side-effect-limited stage:

1. Load and validate all workspace manifests.
2. Read and verify `cora.lock`, if present.
3. Expand dependency kinds, target conditions, and requested features.
4. Ask source providers for candidate versions and package metadata.
5. Solve constraints, verify source identity and content digests, and produce
   an immutable `ResolvedGraph`.
6. Atomically write the lockfile unless `--locked` or `--frozen` forbids it.
7. Fetch and unpack selected sources into the package cache as needed.

Resolution never compiles code. Build-script execution belongs to build
planning and compilation belongs to the normal compiler pipeline.

## Lockfile and reproducibility

`cora.lock` is generated, deterministic TOML with an explicit format version.
It records each resolved package's name, version, source identity, immutable
revision or archive checksum, dependency edges, and selected features, plus the
root manifest digest and resolver version. Package entries are sorted by
canonical identity. The lockfile is checked into applications and workspaces;
library authors may omit it from published archives.

Registry archives must have a verified cryptographic digest before extraction.
Git sources lock to a commit, not a moving branch name. Path dependencies keep
their canonical local source identity; their current content digest participates
in build/cache keys and is checked when building, without pretending that a
lockfile freezes mutable local files. A lockfile format change requires an
explicit version and migration path.

Build outputs are keyed by the resolved graph digest, package interface
digests, selected features, target, profile, compiler, and build-script plan.
Verified archives and unpacked dependency sources live under
`.cora-cache/packages/`; final artifacts remain under `.cora-build/`. See
[`cache.md`](cache.md#directory-layout).

## Source discovery and registry boundary

All sources implement one provider contract: discover versions and manifests,
fetch immutable source bytes, verify identity/digests, and expose a canonical
source identifier. The resolver does not depend on registry-specific URLs or
index formats.

Initial usable sources:

- `path`: a local package directory with `cora.toml`.
- `git`: a repository pinned to an immutable commit. A branch or tag may be
  used to discover the revision when resolving, but `cora.lock` records the
  resulting commit and fetches use that immutable revision.

Local path and pinned-git sources are the initial supported fetch sources.

The resolver talks to a source-provider interface, not directly to Git or
registry protocols. A future named `registry` provider can supply version
metadata and immutable archives with verified digests; its endpoint, index
protocol, transport, authentication, and signing policy are provider
configuration, not manifest syntax. No central registry is assumed to exist
today. A registry request without a configured provider fails clearly and
never falls back to an unrelated source; `cora pkg add NAME` can use a default
registry once one is configured.

The cache and `vendor/` are not registries of record. `vendor/` is an explicit,
checksum-verified mirror for offline/reproducible builds. It is generated only
by an explicit vendor command and its source mapping is recorded in build
metadata.

## `build.cora` and the build graph

The manifest describes ordinary targets. An optional `build.cora` is a
restricted Cora program using the toolchain's `cora::build` API to extend a
build plan with generated sources, custom compile/link steps, installable
artifacts, and target-conditional actions. It uses a Zig-inspired explicit
build graph, not a second language-specific build backend:

```cora
import "cora::build";

pub func build(b: *Build) void {
    const generated = b.add_generated_source(.{
        .name = "version",
        .output = "version.cora",
        .run = b.add_system_command(.{
            .program = "tools/gen_version",
            .inputs = ["VERSION"],
            .outputs = ["version.cora"],
        }),
    });

    const app = b.add_executable(.{
        .name = "garden",
        .root = "src/main.cora",
        .depends_on = generated,
    });
    b.install_artifact(app);
}
```

The API should provide target queries, named build options, dependency edges,
generated files, compile/link artifacts, system-command steps, and install
rules. Every step declares inputs, outputs, target scope, and environment
dependencies. The orchestrator schedules these steps in the same content-
addressed DAG as compiler stages; identical declared inputs produce identical
action keys. Generated files are confined to `.cora-build/`.

Build scripts may extend targets and steps but may not add or rewrite package
dependencies. They run in a restricted host context: network and undeclared
environment/file access are denied; external commands require explicit
workspace policy, and registry packages' build scripts are denied by default.
Build-script outputs and policy are included in build metadata and cache keys.
This offers the useful Zig build-system model—an explicit, cross-target graph
with custom steps—without promising source compatibility with Zig's build API.

## Driver and services

The driver parses a command into a typed request. A session owns diagnostics,
source providers, cache, event bus, and scheduler. `PackageManager` produces a
verified resolved graph; `BuildPlanner` combines that graph with target,
profile, and feature matrices; `BuildScriptRunner` adds validated plan
extensions; `BuildGraph` executes tasks; compiler stages build units; and the
publisher materializes outputs. Each service has one responsibility and passes
immutable, digest-addressed results to the next.

The primary path is:

```text
CLI -> manifest/workspace -> resolve + lock -> fetch/verify -> build plan
    -> build.cora plan extension -> compile/link DAG -> publish outputs
```

`cora pkg add`, `remove`, `update`, `fetch`, `tree`, and `vendor` use package
services without compiling. `cora pkg build` and `cora build` use the same
planner, graph, cache, and publisher.

## Delivery order

1. Parse/validate manifests and implement `pkg init` for path-only projects.
2. Add path dependencies, workspace discovery, graph diagnostics, and
   deterministic lockfile read/write.
3. Add semver resolution, features, lock modes, and git sources.
4. Add the build planner and make `cora build` / `cora pkg build` share one
   execution path.
5. Add the sandboxed build API and content-addressed generated/custom steps.
6. Add local registry/vendoring, then a central registry provider when its
   protocol and trust policy are specified.

At every stage, builds without optional registries or build scripts remain
usable; a failed resolve or fetch must not leave a partially edited manifest,
lockfile, or build output tree.
