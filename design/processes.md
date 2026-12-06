# Process catalog

> Status: **Reference**. These are the long-running workflows that coordinate
> stages, services, and the scheduler. Stage documents define the detailed
> algorithms; this catalog defines triggers, inputs, outputs, parallelism,
> cache boundaries, events, and failure behavior for every process.

Every process follows the same rules:

- it never reads ambient state that is not in its input record;
- it publishes artifacts only through the cache/publisher;
- it emits lifecycle events;
- it is cancellable at bounded intervals;
- it is deterministic for identical inputs;
- it fails locally and lets independent work continue.

## P00 -- Configure and plan a build

| Field | Value |
| --- | --- |
| Trigger | `cora build/check/run/test/...` or an IDE build request |
| Input | CLI args, `cora.toml`, `cora.lock`, `build.cora`, environment (only declared keys), previous build index |
| Output | `BuildPlan`, `BuildMatrix`, `BuildUnit`s, `LinkUnit`s, planning diagnostics |
| Granularity | build / package / target / profile / backend |
| Parallelism | dependency resolution (P25), manifest parsing, target/backend validation |
| Cache | `configure` action keyed by manifest/lock/build-script plan/toolchain/target matrix |
| Events | `build.started`, `build.planned`, `target.selected`, `backend.selected` |
| Failure | invalid manifest/CLI -> exit 2; unsupported target/backend -> planning diagnostic |

Steps:

1. Parse CLI and normalize flags.
2. Load manifest and lockfile; validate schema.
3. Resolve workspace members; use P25 for the dependency graph.
4. Expand target, profile, feature, and backend combinations.
5. Validate target descriptors, backend capabilities, and output kinds.
6. Evaluate `build.cora` (P22) when present and merge its plan extensions.
7. Discover source roots and entry points.
8. Create build units and link units with canonical keys.
9. Deduplicate equivalent units.
10. Build the initial task DAG.
11. Emit the plan and return it to the scheduler.

## P01 -- Discover sources and resolve modules

| Field | Value |
| --- | --- |
| Trigger | planned unit, source change, import discovery |
| Input | package roots, include paths, defines, target sysroot, previous module graph |
| Output | `SourceSnapshot`s, `ModuleGraph`, `CImportUnit`s, diagnostics |
| Granularity | source file / module / C header |
| Parallelism | file loads and import pre-scans |
| Cache | `source` records keyed by source digest/resolution context |
| Events | `source.discovered`, `source.loaded`, `source.changed`, `module.resolved`, `module.cycle` |
| Failure | missing/ambiguous import -> diagnostic; graph remains usable for independent modules |

Steps:

1. Load entry file snapshots.
2. Run an error-tolerant import pre-scan.
3. Resolve each import through package, workspace, sysroot, or C include rules.
4. Enqueue newly discovered modules/headers.
5. Build SCC/topological order.
6. Validate editions, target scopes, and import cycles.
7. Publish graph digest and hand files to lexing/C import.

## P02 -- Lex a source file

| Field | Value |
| --- | --- |
| Trigger | source snapshot ready, or source changed |
| Input | source bytes, `FileID`, `LexerConfig` |
| Output | `TokenStream`, `StringInterner`, diagnostics, optional `TokenArtifact` |
| Granularity | file / changed token window |
| Parallelism | one task per file |
| Cache | `tokens` keyed by source digest + lexer version + options |
| Events | `lex.started`, `lex.completed`, `stage.hit`, `stage.miss` |
| Failure | malformed input is recovered; limits fail the file deterministically |

Steps:

1. Probe token cache.
2. On miss, scan UTF-8 source into token columns.
3. Intern identifiers/literal spellings.
4. Record line-start flags and spans.
5. Record lexical diagnostics and recovery tokens.
6. Verify token invariants.
7. Publish token artifact and hand stream to parser.

On edit, use the incremental prefix/suffix/fence algorithm in
[`lexer.md`](lexer.md).

## P03 -- Parse a source file

| Field | Value |
| --- | --- |
| Trigger | token stream ready, or token digest changed |
| Input | `TokenStream`, `ParserConfig`, previous AST/declaration ranges |
| Output | `AST`, `DeclInfo`s, `ParseError`s, optional `AstArtifact` |
| Granularity | file / top-level declaration |
| Parallelism | one task per file; independent declarations may be parsed speculatively |
| Cache | `ast` keyed by token digest + parser version + grammar features |
| Events | `parse.started`, `parse.completed`, `parse.incremental`, `parse.failed` |
| Failure | errors are stored/reported; a partial AST still flows to CIR for more diagnostics |

Steps:

1. Probe AST cache.
2. On miss, recursive-descent parse declarations and Pratt-parse expressions.
3. Build `NodeList`, extra data, token pool, spans, declaration ranges.
4. Recover locally at synchronization points.
5. Verify AST ranges and declaration layout.
6. Publish AST artifact and hand AST to CIR lowering.

On edit, reuse declarations outside the changed token window.

## P04 -- Lower AST to CIR

| Field | Value |
| --- | --- |
| Trigger | AST ready/updated |
| Input | AST, previous CIR, active `cfg`, CIR schema |
| Output | `CIR`, declaration keys, `InterfaceManifest` seed, diagnostics |
| Granularity | top-level declaration |
| Parallelism | declarations may lower in parallel with deterministic append order |
| Cache | `cir` keyed by AST digest + CIR schema + edition + cfg digest |
| Events | `cir.started`, `cir.declaration.reused`, `cir.completed`, `cir.verify.failed` |
| Failure | malformed AST/CIR -> verifier diagnostic; declaration failures are local |

Steps:

1. Compute a content key for each declaration byte range.
2. Copy unchanged declarations from the previous CIR.
3. Lower changed declarations to structured `Inst`s, params, fields, and types.
4. Intern names/strings deterministically.
5. Build body roots and declaration list.
6. Verify all indices, ranges, and payloads.
7. Publish CIR and hand it to semantic analysis.

## P05 -- Name, type, and layout analysis

| Field | Value |
| --- | --- |
| Trigger | CIR ready; dependency interfaces available |
| Input | CIR, imported `InterfaceManifest`s, `TargetDescriptor`, `CfgContext` |
| Output | `SemanticUnit`, `InterfaceManifest`, diagnostics, generic worklist |
| Granularity | module + declaration + function body |
| Parallelism | modules in topo order; declarations/function bodies in parallel |
| Cache | `sema` keyed by CIR digest + dependency interfaces + target data model/ABI |
| Events | `sema.started`, `sema.interface.ready`, `sema.completed`, `sema.cutoff`, `sema.failed` |
| Failure | name/type/layout errors fail the unit; cascades are suppressed with `Error` type |

Steps:

1. Bind imports and visible symbols.
2. Collect type declarations and validate recursive types.
3. Compute target layouts.
4. Check function signatures and generic bounds.
5. Check bodies, overloads, patterns, and unsafe operations.
6. Evaluate comptime queries on demand (P06).
7. Discover generic instances (P07).
8. Build and digest the public interface.
9. Publish semantic unit and interface.

If the interface digest is unchanged, emit `sema.cutoff` and skip dependents.

## P06 -- Compile-time evaluation

| Field | Value |
| --- | --- |
| Trigger | const query, array length, const generic, cfg, attribute, C macro |
| Input | const body, arguments, target data model, evaluator version, limits |
| Output | `ConstValue`, `ConstArtifact`, diagnostics |
| Granularity | individual query |
| Parallelism | independent queries, memoized/deduplicated |
| Cache | `comptime` keyed by query digest + limits + data model |
| Events | `comptime.started`, `comptime.completed`, `comptime.failed`, `comptime.hit` |
| Failure | cycle/limit/type error -> deterministic diagnostic; no host execution |

Steps:

1. Canonicalize the query key and check memo/cache.
2. Build the typed evaluation environment.
3. Interpret with explicit stacks and fuel.
4. Validate the result against the expected type.
5. Canonicalize and digest the value.
6. Publish the const artifact or negative result.

## P07 -- Monomorphize generic instances

| Field | Value |
| --- | --- |
| Trigger | generic use discovered by sema/mono worklist |
| Input | generic definition CIR, canonical arguments, generic env, target ABI |
| Output | `InstanceArtifact` (specialized CIR/AIR), interface entries, diagnostics |
| Granularity | generic instance |
| Parallelism | independent instances; in-flight deduplication by `InstanceKey` |
| Cache | `mono` keyed by definition + args + env + ABI + mono policy |
| Events | `mono.root`, `mono.instance.created`, `mono.instance.reused`, `mono.instance.verified`, `mono.failed` |
| Failure | bound/cycle/limit error -> diagnostic; negative instance artifact |

Steps:

1. Canonicalize type/const/lifetime arguments.
2. Deduplicate against the instance table and cache.
3. Solve obligations.
4. Substitute the generic body.
5. Lower to AIR.
6. Discover nested instances.
7. Verify and publish the instance.

## P08 -- Lower to AIR and verify

| Field | Value |
| --- | --- |
| Trigger | typed CIR body or specialized instance ready |
| Input | typed body, type/layout table, AIR schema |
| Output | `AIRModule`/`AIRFunction`, verifier digest, diagnostics |
| Granularity | function / instance |
| Parallelism | per function/instance |
| Cache | `air` keyed by typed body digest + AIR schema + safety mode |
| Events | `air.started`, `air.verified`, `air.completed`, `air.verify.failed` |
| Failure | verifier failure -> internal error; body-level lowering error -> diagnostic |

Steps:

1. Create parameters, return place, and locals.
2. Lower expressions and structured control flow to SSA/blocks.
3. Materialize aggregates, drops, defers, and safety checks.
4. Build places and alias metadata.
5. Verify dominance, types, CFG, and terminators.
6. Publish AIR and hand it to safety checking.

## P09 -- Ownership, borrow, and safety checking

| Field | Value |
| --- | --- |
| Trigger | verified AIR ready |
| Input | AIR, type/layout env, safety config, alias/lifetime model version |
| Output | `SafetyArtifact`, diagnostics |
| Granularity | function / instance |
| Parallelism | per function/instance |
| Cache | `safety` keyed by AIR digest + safety model + target data model |
| Events | `safety.started`, `safety.completed`, `safety.failed`, `safety.hit`, `safety.unsafe.boundary` |
| Failure | borrow/move/lifetime diagnostic -> negative artifact; safe code fails, unsafe contracts are checked |

Steps:

1. Build places and CFG liveness.
2. Run move/initialization analysis.
3. Generate and solve lifetime constraints.
4. Walk CFG checking loans, moves, reborrows, and call boundaries.
5. Elaborate drops and `Send`/`Sync` requirements.
6. Validate unsafe operations and contracts.
7. Publish verdict and hand checked AIR to optimization.

## P10 -- Optimize AIR

| Field | Value |
| --- | --- |
| Trigger | safety verdict success |
| Input | checked AIR, pass pipeline, optimization level |
| Output | optimized `AIRArtifact`, pass diagnostics/remarks |
| Granularity | function / instance |
| Parallelism | per function; passes are serial within a function unless proven independent |
| Cache | `air-opt` keyed by AIR digest + pass pipeline + level |
| Events | `air.pass.started`, `air.pass.finished`, `air.completed` |
| Failure | pass verifier failure -> internal error and retry with optimization disabled |

Steps:

1. Verify input AIR.
2. Run the ordered pass pipeline.
3. Track changed/unchanged for cutoff.
4. Re-verify the output.
5. Publish optimized AIR.

## P11 -- Lower and legalize MIR

| Field | Value |
| --- | --- |
| Trigger | optimized AIR + target descriptor ready |
| Input | AIR, target/data layout/ABI, MIR schema, profile |
| Output | `MIRArtifact`, symbol/relocation metadata |
| Granularity | codegen unit / function |
| Parallelism | per function, then per codegen unit |
| Cache | `mir` keyed by AIR digest + target descriptor + pipeline |
| Events | `mir.started`, `mir.lowered`, `mir.pass.*`, `mir.verified`, `mir.failed` |
| Failure | unsupported target operation -> capability diagnostic, not silent emulation |

Steps:

1. Classify ABI parameters/returns.
2. Materialize layouts and stack slots.
3. Legalize custom widths/floats/atomics.
4. Lower control flow, calls, drops, and checks.
5. Select target instructions (direct emitters).
6. Allocate registers (direct emitters).
7. Verify MIR and publish.

## P12 -- Emit code with a backend

| Field | Value |
| --- | --- |
| Trigger | MIR/AIR ready and backend selected |
| Input | `BackendInput`, target, profile, backend capabilities/version |
| Output | object/source/wasm/IR bytes, symbols, relocations, diagnostics |
| Granularity | codegen unit x backend |
| Parallelism | units and backends in parallel |
| Cache | `codegen` keyed by input IR + backend + target + flags |
| Events | `codegen.started`, `codegen.progress`, `codegen.completed`, `codegen.failed`, `codegen.verify.failed` |
| Failure | backend error -> unit failure; malformed output -> quarantine + ICE |

Steps:

1. Validate backend capabilities for target/output.
2. Lower IR to the backend's form.
3. Run backend verification (LLVM verifier, wasm validator, C syntax check).
4. Verify object format/symbols/relocations.
5. Extract symbol addresses.
6. Publish object/source artifact.

## P13 -- Assemble and link

| Field | Value |
| --- | --- |
| Trigger | all link-unit objects ready and verified |
| Input | `LinkPlan`, objects/archives/shared libs/startup/runtime, linker choice |
| Output | executable/library/wasm module, map, symbols, diagnostics |
| Granularity | link unit |
| Parallelism | link units in parallel; one external linker per unit |
| Cache | `link` keyed by plan + input digests + linker version + options |
| Events | `link.planned`, `link.started`, `link.completed`, `link.failed`, `link.symbols.updated` |
| Failure | missing/duplicate symbol, incompatible input, linker error -> diagnostic; no partial output |

Steps:

1. Build and canonicalize the link plan.
2. Validate formats/architectures/ABIs.
3. Probe link cache.
4. Invoke the selected linker driver.
5. Parse linker output into structured diagnostics.
6. Verify output format and symbols.
7. Publish image/library and symbol address manifest.

## P14 -- Publish artifacts

| Field | Value |
| --- | --- |
| Trigger | verified artifact produced |
| Input | `OutputPlan`, verified artifacts/manifests, output policy |
| Output | atomic `.cora-build` output tree, `BuildManifest`, action/manifest cache entries |
| Granularity | artifact / output tree |
| Parallelism | independent artifacts; per-path locks |
| Cache | publish action keyed by output plan + artifact digests + policy |
| Events | `publish.started`, `publish.entry.written`, `publish.manifest.written`, `publish.completed`, `artifact.published` |
| Failure | I/O error -> build error; digest collision or path escape -> quarantine + ICE |

Steps:

1. Validate the output plan: unique paths, no traversal, target/backend match.
2. Verify artifact bytes and manifests.
3. Acquire per-path locks in canonical order.
4. Write temp files on the destination filesystem, fsync, atomically rename.
5. Write the build manifest last; update action records and GC roots.
6. Emit publication events.
7. Never mutate a previously published artifact.

See [`publish.md`](publish.md) for the output layout, manifest schema, and
packaging/install protocol.

## P15 -- Cache probe, verify, and GC

| Field | Value |
| --- | --- |
| Trigger | stage start, explicit cache command, or scheduled maintenance |
| Input | `StageKey`, policy, `.cora-cache` root, manifests |
| Output | hit/miss, artifact bytes, quarantine records, GC report |
| Granularity | key / namespace / whole cache |
| Parallelism | probes parallel; GC single writer |
| Cache | itself |
| Events | `stage.probed`, `stage.hit`, `stage.miss`, `cache.corrupt`, `cache.evicted`, `cache.gc.*` |
| Failure | I/O error -> miss or build error; corruption -> quarantine |

Steps:

1. Compute/validate key.
2. Read action -> manifest -> content.
3. Validate schema/compiler/target/dependencies.
4. Verify digest and (policy-dependent) re-run verifier.
5. On hit, emit and return.
6. On corruption, quarantine and treat as miss.
7. GC marks roots, sweeps unreferenced entries, respects leases.

## P16 -- Schedule events and tasks

| Field | Value |
| --- | --- |
| Trigger | build start, task completion, source/watch event |
| Input | task graph, event queue, epoch, worker pool |
| Output | executed tasks, ordered events, merged results |
| Granularity | task |
| Parallelism | worker pool; DAG dependencies |
| Cache | task-result deduplication by `TaskKey` |
| Events | all `task.*` and lifecycle events |
| Failure | task exception -> internal diagnostic; stale epoch results discarded |

Steps:

1. Submit initial tasks.
2. Mark dependencies ready when satisfied.
3. Deduplicate in-flight keys.
4. Dispatch ready tasks by priority/canonical key.
5. Commit results only for the current epoch.
6. Merge in canonical order.
7. Cancel stale work and drain.
8. Emit build completion.

## P17 -- Import a C header

| Field | Value |
| --- | --- |
| Trigger | `import <...>` or `import c "..."` |
| Input | header path, include paths, defines, target sysroot/descriptor, importer version |
| Output | `CImportArtifact` (CIR declarations, interface, ABI digest, dep info), diagnostics |
| Granularity | header closure / import unit |
| Parallelism | independent header closures |
| Cache | `cimport` keyed by preprocessed token digest + include closure + target + defines |
| Events | `cimport.started`, `cimport.preprocessed`, `cimport.parsed`, `cimport.mapped`, `cimport.completed`, `cimport.failed` |
| Failure | not found/unsupported/ABI mismatch -> diagnostic; no guessed declarations |

Steps:

1. Resolve header and include closure.
2. Preprocess with target macros/defines.
3. Parse C declarations.
4. Map types/layout/ABI to CIR.
5. Verify layouts and calling conventions.
6. Publish cache artifact and add the synthetic module to the graph.

## P18 -- Invalidate incrementally

| Field | Value |
| --- | --- |
| Trigger | source/header/target/flag/manifest change |
| Input | changed keys/digests, dependency graph, build index, change class |
| Output | `DirtySet`, new build epoch, affected task list |
| Granularity | source/declaration/function/instance/object/link |
| Parallelism | reverse graph traversal per changed root |
| Cache | uses interface digests and stage keys; does not write |
| Events | `source.invalidated`, `target.changed`, `build.started(new epoch)` |
| Failure | unknown dependency -> conservative full rebuild |

Steps:

1. Compute changed input digests.
2. Drop unchanged events.
3. Mark source/interface/object roots dirty.
4. Propagate through typed dependency edges.
5. Stop at unchanged interface digests.
6. Invalidate target/backend-scoped work when descriptors change.
7. Build the minimum DAG for the new epoch.

## P19 -- Multi-target / multi-backend build

| Field | Value |
| --- | --- |
| Trigger | build request with multiple targets or backends |
| Input | build matrix, shared frontend cache, per-target descriptors/backends |
| Output | multiple artifact sets, one build manifest |
| Granularity | unit x target x backend |
| Parallelism | shared frontend tasks deduplicated; per-target work parallel |
| Cache | stage keys include target/backend scope |
| Events | `build.planned`, `target.selected`, `backend.selected`, per-unit events |
| Failure | one target failure does not prevent independent targets from completing; build exits nonzero |

Steps:

1. Expand the matrix.
2. Deduplicate target-independent frontend work.
3. Fork at the first target-dependent stage.
4. Run per-target codegen/link in parallel.
5. Merge outputs into distinct directories.
6. Produce a single deterministic build summary.

## P20 -- Watch and rebuild

| Field | Value |
| --- | --- |
| Trigger | file watcher batch |
| Input | changed paths, debounce window, source snapshots, previous build |
| Output | updated build results/diagnostics for the new epoch |
| Granularity | changed files and dependents |
| Parallelism | incremental DAG |
| Cache | all read/write policies apply |
| Events | `watch.batch`, `watch.reset`, `source.changed`, build lifecycle |
| Failure | watcher overflow -> full rescan; persistent error -> keep last good build with a diagnostic |

Steps:

1. Debounce and coalesce file events.
2. Map paths to `FileID`s; compute digests.
3. Ignore unchanged files.
4. Start a new epoch and cancel stale tasks.
5. Run P18 invalidation.
6. Run the minimum DAG.
7. Atomically replace diagnostics and publish outputs.
8. On overflow, reset watchers and rebuild fully.

## P21 -- Collect and emit diagnostics

| Field | Value |
| --- | --- |
| Trigger | any stage reports a diagnostic, or build flush/finish |
| Input | diagnostic records, source manager, config, format |
| Output | human/JSON/SARIF output, counts, exit code |
| Granularity | diagnostic batch |
| Parallelism | ingestion parallel; flush single-writer |
| Cache | negative artifacts store diagnostics; presentation settings are not cached |
| Events | `diagnostic.reported`, `diagnostic.flushed`, `diagnostic.suppressed` |
| Failure | emitter error -> telemetry error, not a compiler crash |

Steps:

1. Filter by configured level.
2. Format lazily.
3. Buffer under the engine mutex.
4. On flush, sort/deduplicate deterministically.
5. Apply error limit after sorting.
6. Emit through configured emitters.
7. Update counts and exit code.

## P22 -- Evaluate `build.cora`

| Field | Value |
| --- | --- |
| Trigger | `cora build/check/run/test/bench`, or a manifest/build-script change |
| Input | `build.cora`, build API version, host toolchain, manifest, lockfile, target matrix, declared environment |
| Output | plan extensions, generated sources, custom steps, diagnostics |
| Granularity | build script / generated step |
| Parallelism | independent declared steps; script evaluation itself is serial |
| Cache | `BuildScript` keyed by script digest + API/host/compiler + manifest/lock + target matrix + declared environment |
| Events | `build.script.started`, `build.script.completed`, `build.script.failed`, `stage.hit/miss` |
| Failure | deterministic error -> configure error (exit 2); no partial build tree |

Steps:

1. Load and verify `build.cora` against the build API version.
2. Probe the `BuildScript` cache; on a hit, restore the plan extensions.
3. On a miss, compile and run the script with the host toolchain and restricted
   `cora::build` API.
4. Validate every declared input/output and reject undeclared I/O.
5. Merge plan extensions with manifest targets; dependency resolution remains
   manifest/lock-only.
6. Publish the plan extension and generated-source tasks.
7. Cache the result; never cache a partially executed script.

Declared custom steps are scheduled as ordinary cached actions. Their key
includes the program digest, arguments, declared inputs and outputs,
environment, and target; their outputs materialize under
`.cora-build/<target-triple>/<profile>/generated/`.

## P23 -- Discover, build, and run tests

| Field | Value |
| --- | --- |
| Trigger | `cora test`, IDE test request, or CI test job |
| Input | test roots, `*_test.cora` files, ASTs, `test` profile, target/runner, filter/tags/shard |
| Output | `TestIndex`, test binaries with generated wrappers/table, test results, diagnostics, exit status |
| Granularity | test target / test case / section |
| Parallelism | AST discovery per file; test binaries built in parallel; execution concurrency configurable |
| Cache | `test-index` by AST/config; compilation uses ordinary stage caches; execution results only for `hermetic` targets with `--cache-test-results` |
| Events | `test.discovered`, `test.started`, `test.case.started`, `test.case.finished`, `test.finished`, `test.failed` |
| Failure | compile/link failure -> build error; failed test -> non-zero exit; missing runner -> diagnostic |

Steps:

1. Classify `test/`, `tests/`, `*_test.cora`, and explicit manifest targets.
2. Parse source modules, collect top-level test-like functions from the AST, and
   publish a deterministic `TestIndex`.
3. Apply `--list`, filters, tags, skip rules, and sharding for the run plan; the
   full discovered set remains the compilation input unless a target is
   explicitly narrowed.
4. In S04, validate signatures and lower each entry to CIR `TestEntry` plus a
   `cora_test_<id>` wrapper body with the fixed C ABI.
5. For each target, generate the sorted descriptor table and harness CIR after
   target layout is known, then build and link through the ordinary
   backend/link pipeline.
6. Start the configured runner (native, emulator, or custom) per target and run
   cases in canonical order. Restart the remaining selection after a crash.
7. Write results and logs to `.cora-build/reports/test/`.
8. Return non-zero if any test fails; keep independent target results.

## P24 -- Build and run benchmarks

| Field | Value |
| --- | --- |
| Trigger | `cora bench`, `cora test --bench`, or a dedicated CI benchmark job |
| Input | benchmark targets from test modules and `benches/`, `bench` profile, calibration options, baseline |
| Output | benchmark binaries, measurements, report, regression verdict |
| Granularity | benchmark target / case / sample |
| Parallelism | build in parallel; measurements run with controlled concurrency |
| Cache | benchmark binaries use ordinary stage caches; measurements are never cached |
| Events | `benchmark.started`, `benchmark.case.finished`, `benchmark.finished`, `benchmark.failed` |
| Failure | build failure -> build error; runner failure -> benchmark error; regression only with `--fail-on-regression` |

Steps:

1. Discover `bench`, `bench_*`, and `test_bench` entries in test modules and
   `benches/` targets, or use explicit `[[bench]]` entries.
2. Build with the `bench` profile through the normal pipeline and generated CIR
   wrappers.
3. Warm up, calibrate `B.N`, then collect the configured samples with a fixed
   seed and controlled concurrency.
4. Record wall/CPU time, allocations, custom metrics, and environment metadata.
5. Write results and baselines to `.cora-build/reports/bench/`.
6. Compare with the baseline when requested and report the first regression.

## P24B -- Run a fuzz campaign

| Field | Value |
| --- | --- |
| Trigger | `cora test --fuzz PATTERN` or a dedicated CI fuzz job |
| Input | fuzz entries from test modules, seed corpus, cached corpus, coverage capability, fuzz options |
| Output | new corpus inputs, crash reproducers, coverage summary, fuzz report |
| Granularity | fuzz target / worker / input |
| Parallelism | workers run in separate processes; corpus updates are content-addressed |
| Cache | inputs stored under `testdata/fuzz/<target>/`; campaign results are reports, not compiler cache entries |
| Events | `fuzz.started`, `fuzz.seed`, `fuzz.new_interest`, `fuzz.crash`, `fuzz.finished` |
| Failure | crash/timeout is a found failure; missing coverage capability is a warning unless `--require-coverage` |

Steps:

1. Discover fuzz entries and decode registered seeds through the deterministic
   type schema.
2. Run seeds as regression subtests during ordinary `cora test`; stop mutation
   if a seed fails.
3. For an explicit campaign, load the seed and cached corpora and start worker
   processes.
4. Persist each candidate before execution, mutate, and record new coverage.
5. Minimize and save crashes as content-addressed reproducers.
6. Update the corpus atomically and write the campaign report.

## P25 -- Resolve, fetch, and verify packages

| Field | Value |
| --- | --- |
| Trigger | `cora build/test/bench`, `cora add/remove/update/fetch`, or a lockfile change |
| Input | `cora.toml`, `cora.lock`, registry index, path/git sources, cache policy |
| Output | resolved graph, lockfile update, verified package sources, diagnostics |
| Granularity | package / dependency edge |
| Parallelism | index reads, downloads, checksum verification |
| Cache | `Package` namespace keyed by source, version, checksum, and registry metadata |
| Events | `package.resolved`, `package.fetched`, `package.verified`, failure event |
| Failure | conflict/unresolvable/checksum mismatch -> exit 2; offline miss -> diagnostic |

Steps:

1. Parse requirements and existing lockfile.
2. Resolve one version per package; report the full requirement chain on conflict.
3. Fetch missing archives into `.cora-cache/packages` and verify checksums.
4. Unpack verified sources; never execute a dependency build script implicitly.
5. Write the lockfile atomically after a successful resolution.
6. Hand the resolved graph to P00; never write `.cora-build` outputs.

## P26 -- Publish a package archive

| Field | Value |
| --- | --- |
| Trigger | `cora package` or `cora publish` |
| Input | verified build manifest/output tree, package metadata, archive policy |
| Output | reproducible archive, registry metadata, publication result |
| Granularity | package version |
| Parallelism | archive creation per package; uploads independent |
| Cache | `Package`/`Publish` entries; archive digest recorded in registry index |
| Events | `package.archive.started/completed/failed`, `package.publish.started/completed/failed` |
| Failure | missing manifest/verification or non-deterministic archive -> error; no partial publish |

Steps:

1. Read the build manifest and verify every referenced artifact.
2. Collect source, manifest, optional `build.cora`, README, and license.
3. Normalize members, timestamps, and permissions; reject non-determinism.
4. Write the archive to `.cora-build/package/` and record its digest.
5. Upload only with `cora publish`; verify the registry response.
6. Never include `cora.lock`, `.cora-cache`, `.cora-build`, or generated files.

## Cross-process ordering

For a single build, the canonical order is:

```text
P25 -> P00 -> [P22] -> P01 -> P02 -> P03 -> P04
    -> [P05 <-> P06 <-> P07] -> P08 -> P09 -> P10 -> P11 -> P12 -> P13 -> P14
```

P23 and P24 run after P14 when requested. P26 runs after a successful build and
P14. P15-P21 act across all stages. Multi-target and multi-backend builds fork
after P01/P04 and merge only at P14/P19. Independent units may execute any stage
in parallel as long as their DAG dependencies are satisfied.
