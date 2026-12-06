# Cora compilation pipeline

> Status: **Reference** for the target architecture. Individual stage documents
> record what is implemented today. The driver is currently a stub; the lexer,
> parser, AST, CIR, partial semantic analysis, partial AIR, C backend, and cache
> primitives exist as separately tested components.

Cora compiles as a **query-driven, event-driven task graph**, not as one fixed
function call chain. Each stage is a service that consumes content-addressed
inputs and produces a content-addressed artifact. The scheduler decides what can
run in parallel, what can be restored from cache, and what must be recomputed
after a source or dependency change.

## Goals

- Fast edit, check, and build loops through fine-grained incrementality.
- Cross compilation as a first-class operation, with no host C toolchain
  required for parsing, checking, or target-independent analysis.
- Multiple targets, architectures, platforms, and backends in one invocation.
- Deterministic, reproducible output despite parallel execution.
- Safe reuse: any cache or interface artifact is verified before use.
- Built-in C interop with no bindgen, IDL, or generated binding step.
- Rust-style ownership and borrowing in safe code, with explicit `unsafe`
  boundaries.

## Two principal IRs and one backend IR

Cora follows Zig's successful split between a declaration/file IR and a typed
per-function IR:

| IR | Scope | Typed? | Serializable? | Purpose |
| --- | --- | --- | --- | --- |
| **CIR** (Cora Intermediate Representation) | One module or declaration unit | No, but carries type syntax and declaration metadata | Yes; stable interface artifact | Frontend/backend boundary, separate compilation, incremental reuse |
| **AIR** (Analyzed Intermediate Representation) | One function or generic instance | Yes, typed SSA | Yes | Safety verification, optimization, backend input |
| **MIR** (Machine Intermediate Representation) | One codegen unit | Yes, target-lowered | Yes | ABI lowering, legalization, register allocation, target-specific codegen |

CIR and AIR are the two **principal** IRs. MIR is deliberately subordinate: it
does not change language semantics, it only makes target decisions. The C and
custom backends may consume AIR directly; LLVM and WebAssembly backends consume
MIR. A backend declares which input kinds it accepts in its capabilities.

Why this split:

- CIR can be parsed, hashed, cached, and shared without committing to a target
  layout. It is the right unit for interfaces and separate compilation.
- AIR has enough structure to prove ownership, initialization, aliasing, and
  type safety before optimization.
- MIR isolates the backend from source-level constructs such as generics,
  lifetimes, and high-level memory operations.
- The boundary between CIR and AIR is a verifier gate, so a malformed or stale
  artifact cannot silently change program meaning.

## Pipeline at a glance

```text
  CLI + manifest + target matrix
                |
                v
  +-----------------------------+
  | S00 Session / build planner |<------ target registry, backend registry
  +--------------+--------------+
                 | BuildPlan
                 v
  +-----------------------------+
  | S01 Source + module graph   |<------ packages, imports, C headers, sysroot
  +--------------+--------------+
                 | SourceSnapshot, ModuleGraph
                 v
  +-----------------------------+
  | S02 Lex                     |-------> TokenArtifact
  +--------------+--------------+
                 | TokenStream
                 v
  +-----------------------------+
  | S03 Parse                   |-------> AstArtifact
  +--------------+--------------+
                 | AST
                 v
  +-----------------------------+
  | S04 Lower to CIR            |-------> CIR (untyped bodies, declarations, test metadata)
  +--------------+--------------+
                 | CIR
                 v
  +-----------------------------+
  | S05 Resolve / type / layout |<------ imported interfaces, target data model
  | S06 Comptime evaluation     |
  | S07 Monomorphization        |-------> SemanticUnit, InterfaceManifest
  +--------------+--------------+
                 | typed declarations + generic instances
                 v
  +-----------------------------+
  | S08 Lower to AIR + verify   |-------> AIRArtifact (typed SSA per function)
  +--------------+--------------+
                 | AIR
                 v
  +-----------------------------+
  | S09 Ownership / borrow /    |-------> SafetyArtifact
  |     initialization / drops  |
  +--------------+--------------+
                 | verified AIR
                 v
  +-----------------------------+
  | S10 AIR optimization        |-------> Optimized AIRArtifact
  +--------------+--------------+
                 | optimized AIR
                 v
  +-----------------------------+
  | S11 Lower / legalize to MIR |-------> MIRArtifact (target-specific)
  +--------------+--------------+
                 | MIR
        +--------+---------+---------+
        |                  |         |
        v                  v         v
  +-------------+   +-------------+  +------------------+
  | S12 LLVM    |   | S12 Wasm    |  | S12 C / custom   |
  +------+------+   +------+------+  +--------+---------+
         |                 |                  |
         +--------+--------+---------+--------+
                  | object files, C source, wasm objects
                  v
  +-----------------------------+
  | S13 Link                    |<------ system libs, CRT, C objects, linker
  +--------------+--------------+
                 | executable, static/shared library, wasm module
                 v
  +-----------------------------+
  | S14 Publish / package       |-------> reproducible artifact set
  +-----------------------------+
```

The diagram shows one target. A build matrix fans out after S01 and can share
S02-S04 work across targets when the stage's `TargetScope` permits it. S05 and
later normally fork by target because layout, ABI, and `cfg` are target
dependent. S12 forks by codegen unit; S13 forks by link unit.

## Stage contracts

| ID | Stage | Input | Output | Cache namespace | Principal unit | Target scope |
| --- | --- | --- | --- | --- | --- | --- |
| S00 | Session / planner | CLI, manifest, lockfile, `build.cora`, env | `BuildPlan` + plan extensions | `configure` / `BuildScript` | build request | all targets |
| S01 | Source discovery | `BuildPlan`, packages, imports | `SourceSnapshot`, `ModuleGraph` | `source` | file / module | file path + cfg |
| S02 | Lex | source bytes | `TokenArtifact` | `tokens` | source file | independent |
| S03 | Parse | tokens | `AstArtifact` | `ast` | source file, declaration ranges | independent |
| S04 | CIR lowering | AST + test discovery config | `CIR` (including test entries/wrappers) | `cir` | declaration | cfg only |
| S05 | Name/type/layout | CIR + dependency interfaces | `SemanticUnit` | `sema` | module + declaration | data model + ABI |
| S06 | Comptime | CIR/AIR const expressions | `ConstArtifact` | `comptime` | const query | data model |
| S07 | Monomorphization | generic item + instance args | `InstanceArtifact` | `mono` | generic instance | data model + ABI |
| S08 | AIR lowering | typed CIR body | `AIRArtifact` | `air` | function / instance | independent |
| S09 | Safety checks | AIR | `SafetyArtifact` | `safety` | function / instance | independent |
| S10 | AIR optimization | checked AIR | optimized `AIRArtifact` | `air-opt` | function / instance | independent |
| S11 | MIR lowering | optimized AIR | `MIRArtifact` | `mir` | codegen unit | full target |
| S12 | Backend emission | MIR/AIR | object, C source, wasm object | `codegen` | unit x backend | full target + backend |
| S13 | Link | objects + libraries + link plan | image, library, wasm module | `link` | link unit | full target + linker |
| S14 | Publish | final artifacts | manifest + output tree | `package` | build | full target |

`TargetScope` is explained in [`targets.md`](targets.md). A stage whose scope is
`independent` can share its artifact across every target in a build matrix.
Typical multi-target builds therefore parse once, lower to CIR once, then fork
at semantic analysis for each distinct data model/ABI.

Builtin modules are resolved during S01 from the toolchain sysroot before
workspace, path, git, or registry packages. They are compiler-owned and
versioned with the toolchain, not pinned by `cora.lock`.

### Tool workflows

Testing, benchmarking, and package management are not additional compiler
stages. They are workflows built on S00-S14:

- `cora test` builds test targets through the normal pipeline with the `test`
  profile, then executes them with the builtin harness or a configured runner.
  Discovery is a query over the S03 AST; S04 lowers each entry to a
  target-independent CIR wrapper and `TestEntry`, and the harness generator
  builds the target-specific table after layout, so every backend emits the
  same `cora_test_<id>` C ABI. Filtering, tags, and sharding select entries at
  run time and do not change the compilation key.
- `cora bench` builds benchmark targets with the `bench` profile, then measures
  them with the builtin harness. `cora test --bench` runs benchmark entries
  discovered in test modules and `benches/` targets.
- `cora test --fuzz PATTERN` runs the fuzz workflow: seed regression is part of
  ordinary tests, while mutation and coverage instrumentation only run in an
  explicit fuzz campaign.
- `cora pkg add/remove/update/fetch/vendor` resolves and verifies packages
  before S00; top-level legacy spellings may alias these commands. They never
  compile code.
- `cora pkg build` is an alias for `cora build` and uses the same S00-S14 graph.
- `cora package` reads the S14 build manifest and creates an archive; it never
  recompiles.
- `build.cora` is evaluated by S00 and extends the plan; it cannot bypass the
  manifest, dependency resolution, or the scheduler.

See [`structure.md`](structure.md) for directory ownership and
[`toolchain.md`](toolchain.md) for command behavior.

## Canonical build sequence

For one unit and one target:

1. The planner loads the manifest, resolves the workspace and lockfile,
   evaluates an optional deterministic `build.cora` (see
   [`toolchain.md`](toolchain.md#build-scripts-buildcora)), expands the
   target/backend matrix, and creates a `BuildUnit` for each
   `(package, source unit, target, profile, backend)` combination.
2. The source stage loads file snapshots and resolves imports. C headers become
   `CImportUnit` nodes in the same module graph. Cycles are diagnosed at this
   boundary unless the import kind explicitly permits them.
3. The scheduler probes the CAS for the tokens, AST, and CIR stages. A hit
   restores the artifact and emits `stage.hit`; a miss enqueues the producer.
4. CIR lowering publishes a declaration-keyed artifact. Unchanged declarations
   are copied from the previous CIR by content key.
5. Semantic analysis resolves names, checks types, evaluates layouts, evaluates
   comptime queries, and discovers generic instances. It publishes the public
   `InterfaceManifest` and its digest.
6. If the interface digest is unchanged from the previous build, every
   dependent unit can cut off: their semantic and backend work is still valid.
7. AIR lowering, safety checking, and optimization run per function. These
   stages are safely parallel because each function owns its own AIR.
8. MIR lowering is per codegen unit. ABI classification and layout are
   target-specific; this is the first stage that cannot be shared across
   targets with different ABIs.
9. Backends emit objects or source. Each backend verifies its own output and
   publishes a manifest that names the target, data layout, ABI, and relocations.
10. The linker consumes the object set and produces the requested image. The
    link key includes object digests, library digests, link order, and linker
    identity/version.
11. Publishing writes artifacts to the output tree and the action cache. The
    final build manifest records every artifact digest and the full input set.

## Cache boundaries

Every stage is content-addressed. The cache key is derived from a canonical
`StageContext`; the artifact is stored by the SHA-256 of its bytes. See
[`cache.md`](cache.md) for the full protocol.

| Stage | Key inputs | Artifact | Early cutoff signal |
| --- | --- | --- | --- |
| Tokens | source digest, lexer version, lexer options, file identity | token columns + interner | token digest |
| AST | token digest, parser version, grammar features, recovery policy | serialized AST | AST digest |
| CIR | AST digest, CIR schema, language edition, target `cfg` digest | CIR + declaration keys | declaration keys |
| Interface | CIR digest, sema version, target ABI/data model, visibility/features | public interface manifest | interface digest |
| Comptime | const body digest, argument digests, evaluator version, data model | value + layout | value digest |
| Mono | generic definition digest, instance arg digests, ABI digest | specialized CIR/AIR | instance digest |
| AIR | typed body digest, AIR schema, safety mode | AIR | AIR digest |
| Safety | AIR digest, safety config, trait/env digest | safety verdict + diagnostics | unchanged AIR digest |
| AIR opt | AIR digest, pass pipeline digest, opt level | optimized AIR | optimized AIR digest |
| MIR | AIR digest, target descriptor, MIR schema | MIR | MIR digest |
| Codegen | MIR/AIR digest, backend id + version, target, flags | object/source | object digest |
| Link | object digests, library digests, link plan, linker version | image/library | image digest |
| Publish | output plan digest, artifact digests, publish policy | output tree + build manifest | manifest digest |

A stage may also publish a **negative artifact** (failure diagnostics keyed by
the same inputs). Negative results are valid only for the same compiler,
schema, and target context and are invalidated when any key input changes.

## Incremental model

Incrementality has four levels:

1. **Text/token level.** The lexer reuses the unchanged prefix and suffix and
   re-lexes only the changed window, resynchronizing at a safe token/line fence.
2. **Declaration level.** The parser reuses top-level declarations whose token
   ranges were untouched. The CIR lowerer reuses declaration bodies by content
   key.
3. **Interface level.** Type checking produces a compact public interface digest.
   If the digest is unchanged, dependents skip semantic and backend work.
4. **Artifact level.** Objects, symbol addresses, and final links are reused
   when their full input digests are unchanged.

The public interface digest is the most important cutoff. Changing a function
body must not invalidate callers; changing a signature, layout, attribute,
visibility, trait implementation, or ABI must. The change classification table
lives in [`incremental.md`](incremental.md).

## Parallel execution

- The scheduler exposes a DAG of `Task`s with explicit dependencies and a
  `TaskKey` used to deduplicate in-flight work.
- Independent modules, functions, generic instances, backends, targets, and
  link units run concurrently on a fixed worker pool.
- A cache hit is a task result, not a special case in stage code.
- Results are merged in canonical key order. Diagnostics are sorted by
  `(file path, start offset, end offset, severity, code, message)` before they
  are emitted.
- Any stage may be cancelled when its build epoch is superseded. Cancellation
  is cooperative and leaves no published artifact.
- The event bus records `stage.started`, `stage.completed`, `stage.failed`,
  `artifact.produced`, and cache events for observability and replay.

## Multi-target, multi-backend builds

The planner expands:

```text
packages x source units x targets x profiles x requested backends
```

into a DAG, then deduplicates equivalent tasks. The result is not a separate
compiler invocation per target: a single session can produce, for example,
Linux x86-64 LLVM objects, Windows x86-64 C objects, and a `wasm32-wasi` module
in one build.

Sharing rules:

- Token and AST artifacts are shared across every target whose source text and
  frontend options match.
- CIR is shared across targets when its `cfg` expansion is identical.
- Semantic, AIR safety, and AIR optimization artifacts may be shared when the
  target data model and ABI are identical.
- MIR and codegen artifacts are per target.
- Link artifacts are per link unit and target.

A backend is selected per target by an explicit precedence order: command line,
manifest, target default. The driver never silently switches backends when a
requested backend lacks a feature. See [`backends.md`](backends.md).

## Failure model

- Parse and analysis failures are recorded as diagnostics and negative
  artifacts for the affected unit.
- A verifier failure is an internal compiler error. The artifact is discarded,
  quarantined if it came from cache, and the unit is rebuilt once; a second
  failure aborts that unit with a diagnostic.
- Link failure reports the linker command, the missing symbols, and the link
  unit inputs without leaking a host-specific absolute path into reproducible
  artifacts.
- Cancellation never publishes partial bytes. Temporary files are removed and
  the previous artifact remains valid.
- The build exit code is non-zero if any unit failed, even if other units
  succeeded.

## Implementation status

| Area | Current state |
| --- | --- |
| Lexer, parser, AST | Implemented with incremental reuse tests. |
| CIR | Partial: AST-to-CIR lowering, declaration reuse, serialization, CIR cache. |
| Sema | Partial: name resolution, types, symbols, basic comptime, generic discovery, basic borrow checks. |
| AIR | Partial: module/instruction container and pass-manager skeleton; verifier and passes not complete. |
| MIR | Proposed; header placeholder only. |
| Backends | C backend exists; LLVM, WebAssembly, and custom backend contracts are proposed. |
| Cache | Partial: CAS, CIR cache, object cache, keys, manifests; action cache and remote cache are proposed. |
| Driver and events | Driver is a stub; event bus/scheduler are proposed. |
| Targets and C interop | Proposed. |

## Related documents

- [`toolchain.md`](toolchain.md) -- manifest, session, build graph, CLI, build
  scripts, tests, benchmarks, packages, watch.
- [`structure.md`](structure.md) -- repository/project layout, builtins, and
  cache/build roots.
- [`source.md`](source.md) -- source manager and module graph.
- [`lexer.md`](lexer.md), [`parser.md`](parser.md), [`ast.md`](ast.md) -- frontend.
- [`cir.md`](cir.md), [`sema.md`](sema.md), [`comptime.md`](comptime.md),
  [`monomorphization.md`](monomorphization.md) -- typed frontend.
- [`borrow-checker.md`](borrow-checker.md) -- safety.
- [`air.md`](air.md), [`mir.md`](mir.md) -- typed and target IRs.
- [`backends.md`](backends.md), [`linker.md`](linker.md),
  [`publish.md`](publish.md) -- output.
- [`c-interop.md`](c-interop.md), [`targets.md`](targets.md) -- platforms.
- [`cache.md`](cache.md), [`events.md`](events.md),
  [`incremental.md`](incremental.md), [`diagnostics.md`](diagnostics.md) --
  shared services.
- [`structs.md`](structs.md), [`processes.md`](processes.md),
  [`files.md`](files.md) -- catalogs.
