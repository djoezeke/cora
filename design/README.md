# Cora design documentation

This directory is the working design for the Cora language, compiler, and
toolchain. It describes the architecture the implementation is converging on,
not a claim that every component already exists. Stage documents state their
implementation status and name the files that own the implementation.

The design is intentionally organized around four questions:

- **Stages**: what work happens, in what order, and at what granularity?
- **Structs**: what data crosses each boundary, and which invariants hold?
- **Processes**: which long-running workflows coordinate stages and services?
- **Files**: where does each responsibility live in the source tree?

## Status legend

| Status | Meaning |
| --- | --- |
| **Implemented** | The behavior exists and is covered by tests in the current tree. |
| **Partial** | A working subset exists; the document describes the remaining target design. |
| **Proposed** | Design only. No production implementation is wired into the driver yet. |
| **Reference** | A catalog, map, or normative summary rather than a single component. |

A design document may contain all four statuses. Each stage document starts with
an explicit status line, and every proposed interface is marked as such where it
could be mistaken for current code.

## Reading order

1. [`pipeline.md`](pipeline.md) -- the canonical stage graph, boundaries, cache
   keys, and execution model.
2. [`toolchain.md`](toolchain.md) -- manifest, driver, session, build graph, CLI,
   build scripts, package management, and watch mode.
3. [`packages.md`](packages.md) -- package/workspace manifests, dependency
   resolution, lockfiles, source providers, and build orchestration.
4. [`structure.md`](structure.md) -- repository and project layout, builtins,
   `.cora-cache`/`.cora-build` ownership, and generated-file rules.
5. [`testing.md`](testing.md) -- built-in test discovery, the target-independent
   test ABI in CIR, the harness, filtering/tags, benchmarks, and fuzzing.
6. The stage documents below, in pipeline order.
7. [`events.md`](events.md), [`cache.md`](cache.md),
   [`incremental.md`](incremental.md), [`targets.md`](targets.md), and
   [`diagnostics.md`](diagnostics.md) -- the services every stage uses.
8. [`structs.md`](structs.md), [`processes.md`](processes.md), and
   [`files.md`](files.md) -- the exhaustive catalogs.

## Stage map

| ID | Stage | Contract | Document | Status |
| --- | --- | --- | --- | --- |
| S00 | Session and build planning | CLI + manifest -> `BuildPlan` | [`toolchain.md`](toolchain.md) | Partial |
| S01 | Source and module discovery | build plan -> source snapshots + module graph | [`source.md`](source.md) | Partial |
| S02 | Lexing | source bytes -> tokens | [`lexer.md`](lexer.md) | Implemented |
| S03 | Parsing | tokens -> AST | [`parser.md`](parser.md) | Implemented |
| S04 | CIR lowering | AST -> CIR | [`cir.md`](cir.md) | Partial |
| S05 | Name, type, and layout analysis | CIR + interfaces -> typed unit | [`sema.md`](sema.md) | Partial |
| S06 | Compile-time evaluation | typed CIR -> constants and layouts | [`comptime.md`](comptime.md) | Partial |
| S07 | Monomorphization | generic item + arguments -> instance | [`monomorphization.md`](monomorphization.md) | Partial |
| S08 | AIR lowering | typed CIR body -> typed SSA | [`air.md`](air.md) | Partial |
| S09 | Ownership and borrow checking | typed AIR -> safety verdict | [`borrow-checker.md`](borrow-checker.md) | Partial |
| S10 | AIR optimization | checked AIR -> optimized AIR | [`air.md`](air.md) | Partial |
| S11 | MIR lowering and legalization | AIR -> target-lowered MIR | [`mir.md`](mir.md) | Proposed |
| S12 | Backend emission | MIR/AIR -> object or source | [`backends.md`](backends.md) | Partial |
| S13 | Assembly and linking | objects -> image, library, or wasm | [`linker.md`](linker.md) | Proposed |
| S14 | Publishing and packaging | artifacts -> reproducible output set | [`publish.md`](publish.md) | Proposed |

Cross-cutting stages and services:

| Service | Purpose | Document |
| --- | --- | --- |
| C interop | Import C headers and export C ABI symbols | [`c-interop.md`](c-interop.md) |
| Content-addressed cache | Verify and reuse work from every stage | [`cache.md`](cache.md) |
| Event bus and scheduler | Coordinate work, parallelism, cancellation, watch mode | [`events.md`](events.md) |
| Target model | Describe platforms, architectures, data models, and ABIs | [`targets.md`](targets.md) |
| Incremental rebuild | Invalidate only affected work and cut off early | [`incremental.md`](incremental.md) |
| Diagnostics | Stable, thread-safe, deterministic compiler messages | [`diagnostics.md`](diagnostics.md) |

Tool workflows built on the same session and cache:

| Workflow | Purpose | Document |
| --- | --- | --- |
| Builtins | Prelude, core/std library, runtime, C ABI shims | [`structure.md`](structure.md#builtins) |
| Build scripts | Deterministic `build.cora` plan extensions | [`toolchain.md`](toolchain.md#build-scripts-buildcora) |
| Testing | Go-style AST discovery, CIR test ABI, harness, filters, tags | [`testing.md`](testing.md) |
| Benchmarking | Built-in benchmark harness, calibration, profiles, baselines | [`testing.md`](testing.md#benchmarks) |
| Fuzzing | Seed regression, typed inputs, coverage-guided corpus | [`testing.md`](testing.md#fuzzing) |
| Package manager | Resolve, fetch, verify, lock, vendor, publish | [`toolchain.md`](toolchain.md#package-manager) |
| Package resolution details | Sources, feature resolver, lockfile, workspace, `build.cora` | [`packages.md`](packages.md) |
| Repository layout | Source, builtin, test, benchmark, cache, build roots | [`structure.md`](structure.md) |

## Architecture invariants

These rules apply to every stage and every proposed optimization.

1. **Correctness before reuse.** An artifact is reused only after its key,
   schema, compiler version, target scope, and content digest are verified. A
   cache miss is always safe; a false hit is a compiler bug.
2. **Verify at every boundary.** Tokens, ASTs, CIR, interfaces, AIR, MIR,
   objects, and cache manifests each have a verifier. A malformed payload never
   reaches the next stage.
3. **Determinism is part of the contract.** For identical inputs, flags,
   compiler version, and target, the emitted artifacts and diagnostics are
   byte-identical. Hash iteration order, thread completion order, wall-clock
   time, and absolute paths never leak into an artifact.
4. **Parallel by default, deterministic in result.** Independent work runs in
   parallel, but public symbol order, artifact order, diagnostic order, and
   cache publication are canonical.
5. **Incremental at the narrowest unit.** A declaration, function, generic
   instance, or codegen unit can be reused without redoing its parent stage.
6. **Failure is local.** A failed unit produces a diagnostic and a negative
   result for that unit. Independent units continue, and the build fails at the
   end with a deterministic error summary.
7. **No hidden work.** Every external input -- source file, imported C header,
   build flag, target descriptor, environment variable used by `cfg`, or
   dependency interface -- is named in the artifact manifest and cache key.
8. **No silent fallback.** If a requested target or backend cannot emit the
   requested artifact, the build fails with a diagnostic. The driver never
   substitutes a different backend without an explicit user request.
9. **Two principal IRs.** CIR is the stable, serializable, declaration-level
   IR. AIR is the typed SSA verification and optimization IR. MIR is a
   backend-facing lowering, not a third language-level IR.
10. **Interop is typed, not textual.** C declarations are parsed and imported
    into the same CIR/type system as Cora declarations. Generated binding
    files are not part of the default path.
11. **Cache and build are separate roots.** `.cora-cache` holds verified,
    content-addressed reuse data; `.cora-build` holds materialized outputs.
    Cleanup, sharing, and publication never conflate them.

## Keeping the design current

- A stage document owns its inputs, outputs, structs, process, cache key,
  events, verifier, and source files.
- `structs.md` is the exhaustive index; any new struct that crosses a stage
  boundary must be listed there.
- `processes.md` is the exhaustive workflow index; any new long-running
  workflow or service loop must be listed there.
- `files.md` maps every production, public-header, tool, and test file to its
  stage. New files should be added in the same change that introduces them.
- `pipeline.md` is the source of truth for stage IDs and cache boundaries. If a
  stage changes its contract, update `pipeline.md`, the stage document, and the
  catalogs together.
- Design is not implementation. When behavior lands, change the status line and
  add or update the matching test under `tests/Cora/`.
