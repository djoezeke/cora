# Incremental compilation and reproducibility

> Status: **Partial**. Incremental lexing and parsing are implemented and
> tested; CIR declaration reuse and the CIR/object caches exist. The query
> database, persistent build index, interface cutoff, symbol address cache, and
> watch-mode invalidation are target design.

Incrementality is a correctness property, not a best-effort optimization. A
reused artifact must be provably equivalent to recomputing it from the current
inputs. A false invalidation costs time; a false reuse is a miscompile.

## Four levels of reuse

| Level | Unit | Reuse mechanism |
| --- | --- | --- |
| Text | token window | Incremental lexer prefix/suffix reuse |
| Syntax | top-level declaration | Incremental parser declaration copy |
| Interface | public module surface | Interface digest early cutoff |
| Artifact | function, object, link | Stage cache with full input keys |

Each level has its own change classification and its own verifier. Lower levels
never bypass higher-level correctness checks.

## Query model

The compiler is a query engine. A query is a pure function of a key:

```cpp
struct QueryKey {
    StageId stage;
    UnitId unit;
    core::Digest inputs;
    core::Digest context;
};

struct QueryResult {
    core::Digest artifact;
    std::vector<QueryKey> dependencies;
    Revision revision;
    bool succeeded = false;
};

class QueryEngine final {
public:
    QueryResult query(const QueryKey &key, QueryFn fn);
    void invalidate(const DirtySet &dirty);
    Revision currentRevision() const;
};
```

Rules:

- A query result records the exact keys it read. Those keys become dependency
  edges in the query graph.
- A query never reads ambient state. Everything it needs is a key input or an
  explicit dependency.
- Queries are memoized in memory for the session and in the persistent index
  across sessions.
- A query cycle is an internal error unless the language explicitly allows
  recursive interfaces (for example recursive types through indirection).
- Query results are immutable; invalidation removes them rather than mutating
  them.

## Dependency graph

```text
source digest
  -> tokens
  -> AST
  -> CIR declaration
  -> semantic unit
  -> interface digest
  -> generic instance
  -> AIR
  -> safety verdict
  -> optimized AIR
  -> MIR
  -> object
  -> link
```

Edges are typed:

| Edge | Meaning |
| --- | --- |
| `SourceOf` | file bytes produce tokens |
| `SyntaxOf` | tokens produce AST |
| `LoweredFrom` | AST produces CIR |
| `AnalyzedFrom` | CIR produces semantic unit |
| `Implements` | interface depends on imported interfaces |
| `Instantiates` | generic instance depends on definition + arguments |
| `CheckedBy` | AIR safety depends on AIR and env |
| `OptimizedFrom` | optimized AIR depends on AIR + pipeline |
| `LoweredToMIR` | MIR depends on AIR + target |
| `EmittedBy` | object depends on MIR/AIR + backend |
| `LinkedFrom` | image depends on objects + libraries |

`DependencyGraph` supports:

- forward and reverse traversal;
- dirty-set propagation;
- SCC detection for diagnostics and cycle checks;
- serialization to the persistent build index;
- stable iteration by canonical key.

## Change classification

Not every edit invalidates every stage. The driver classifies changes after
parsing/lowering; a purely textual change can be lower-impact than a semantic
one.

| Change | Tokens | AST | CIR | Interface | AIR | Object | Link |
| --- | --- | --- | --- | --- | --- | --- | --- |
| Whitespace/comment only | reuse | reuse | reuse | reuse | reuse | reuse | reuse |
| Function body expression edit | re-lex window | reparse decl | rebuild decl | unchanged if body-only | rebuild function | rebuild object | relink if addresses change |
| Local variable rename | re-lex | reparse decl | rebuild decl | unchanged | rebuild function | rebuild object | link reuse |
| Function signature change | re-lex | reparse | rebuild | **changed** | rebuild | rebuild | relink dependents |
| Struct field order/layout | re-lex | reparse | rebuild | **changed** | rebuild users | rebuild | relink |
| Attribute affecting ABI/linkage | re-lex | reparse | rebuild | **changed** | rebuild | rebuild | relink |
| Private constant value | re-lex | reparse | rebuild | unchanged | rebuild users | rebuild | link reuse |
| Public constant value | re-lex | reparse | rebuild | **changed** | rebuild users | rebuild | relink |
| Import added/removed | re-lex | reparse | rebuild | **changed** | may rebuild | rebuild | relink |
| C header changed | re-import | n/a | rebuild C unit | **changed** if ABI | rebuild users | rebuild | relink |
| Target/backend flag | reuse | reuse | maybe reuse (cfg) | maybe changed | maybe rebuild | rebuild | relink |
| Compiler version | invalidate all | invalidate | invalidate | invalidate | invalidate | invalidate | invalidate |

The classification is conservative. If the compiler cannot prove that a change
is body-only, it treats it as interface-affecting.

## Invalidation algorithm

On a source change:

1. Compute the new source digest. If unchanged, ignore the event.
2. Mark the source query dirty.
3. Re-run tokens/AST. If the token and AST digests are unchanged (for example a
   comment edit that still changes source bytes but not tokens), cut off
   immediately.
4. For each changed declaration, rebuild CIR. Compare declaration keys and the
   interface digest.
5. If the interface digest is unchanged, mark downstream interface queries
   clean and stop propagation.
6. If the interface changed, invalidate semantic dependents, generic instances
   that use the interface, AIR safety, MIR, objects, and link units.
7. For body-only changes, invalidate only the affected function's AIR, safety,
   MIR, object, and link.
8. Recompute the dirty DAG in topological order, in parallel where independent.
9. Publish new artifacts; keep old ones until GC.
10. Re-link only link units whose input object set or symbol addresses changed.

Reverse dependency traversal uses the interface digest as a cutoff: if a
dependent's recorded dependency digest equals the new interface digest, its
result is still valid even if an ancestor changed.

## Granularity

| Artifact | Reuse unit | Invalidation key |
| --- | --- | --- |
| Tokens | file | source digest + lexer config |
| AST | file / declaration | token digest + parser config |
| CIR | declaration | AST declaration digest + cfg |
| Sema | module + declaration | CIR digest + dependency interfaces + target data model |
| Comptime | const query | function/expr digest + args + data model |
| Mono | instance | definition + canonical args + env |
| AIR | function/instance | typed body digest + AIR schema |
| Safety | function/instance | AIR digest + safety model |
| AIR opt | function/instance | AIR digest + pass pipeline |
| MIR | codegen unit | optimized AIR + target descriptor |
| Object | unit x backend | MIR/AIR + backend + target + flags |
| Link | link unit | object/library digests + link plan |
| Publish | output tree | output plan + artifact digests + policy |

A declaration is the smallest frontend unit that can be reused without
re-parsing its parent. A function is the smallest analysis/codegen unit. A
codegen unit (one or more functions/objects) is the smallest backend unit.

## Early cutoff

The interface digest is the primary cutoff. It must include:

- signatures, generic bounds, and ABI;
- public type layouts (target-specific digest);
- visibility and re-exports;
- public constants and their values;
- trait implementations and associated items;
- attributes affecting linkage, layout, safety, or diagnostics;
- generic bodies available for cross-crate instantiation;
- language edition/schema.

It must exclude:

- private function bodies;
- diagnostics;
- source paths and formatting;
- declaration order that does not affect name resolution;
- timestamps and build ids.

If an edit changes only a private body, the interface digest is unchanged and
every dependent unit is skipped. The edited unit still rebuilds its own AIR,
safety, object, and link.

## Persistent build index

The in-memory query database is backed by an on-disk index under the cache root.
The cache root is `.cora-cache/` by default; the materialized output tree is the
separate `.cora-build/` root described in [`structure.md`](structure.md).

```text
.cora-cache/v1/index/
  units/<unit-key>.json
  interfaces/<interface-digest>.json
  deps/<unit-key>.json
  symbols/<object-digest>.json
  plans/<build-input-digest>.json
```

`UnitCacheRecord` stores:

- unit key and full input digest set;
- stage keys and artifact digests;
- public interface digest;
- dependency interface digests;
- object digest and symbol address manifest digest;
- diagnostics summary;
- compiler/language/target/backend versions;
- verification records.

A fast-path lookup can answer "is this unit already fully built?" without
loading CIR or AIR. It still verifies the record schema, compiler version, input
digests, and manifest before reusing the object. The record is an index, not a
trusted proof; the manifest and artifact is the proof.

## Watch mode

1. Watcher emits a debounced batch of changed paths.
2. Session maps paths to `FileID`s and snapshots; unchanged digests are dropped.
3. Query engine marks affected source queries dirty.
4. A new build epoch starts; old tasks are cancelled.
5. Dirty propagation uses the change classification to avoid invalidating
   unrelated interface dependents.
6. The scheduler runs the minimum DAG.
7. Diagnostics from the new epoch replace the old set atomically.
8. If the watcher overflows, the session performs a full rescan and rebuild
   instead of guessing.

Watch latency is bounded by the debounce window plus the dirty DAG, not by a
full recompile of the workspace.

## Object, symbol, and link reuse

- An object is reused when its `ObjectInput`/stage key and content digest match.
- A body-only change that keeps symbol addresses can reuse the link plan and
  relink only the affected objects.
- A signature/layout change invalidates the symbol address manifest for that
  object and every dependent link.
- The linker may perform partial relinking only when object contents and symbol
  addresses are unchanged; otherwise it runs a normal link.
- The final link artifact is cached by the full link key.

## Multi-target incrementality

- Tokens and AST are shared across targets with identical source/config.
- CIR is shared when `cfg` expansion is identical.
- Sema/AIR safety are shared when the data model and ABI digest are identical.
- MIR/object/link are per target.
- A target descriptor change dirties only target-scoped work.
- A build for a new target can reuse frontend artifacts from an existing target
  and fork at sema or MIR.

## Reproducibility

Incremental and clean builds must produce identical bytes. The cache and build
roots have independent lifetimes: deleting `.cora-build` and republishing from
`.cora-cache` must produce the same bytes as deleting both roots and recompiling
from source. Requirements:

- canonical serialization and stable sort everywhere;
- no absolute paths, timestamps, random seeds, pids, host names, or locale in
  artifacts;
- content-derived build ids and stable symbol mangling;
- deterministic archive/link order;
- deterministic diagnostic order;
- fixed hash iteration order or sort before output;
- path remapping applied consistently in debug info, C `#line`, and linker map;
- `SOURCE_DATE_EPOCH` honored where a format requires time;
- `--reproduce` builds twice (clean and incremental) and compares artifact
  digests, reporting the first mismatch with its key.

## Correctness invariants

1. Every cached result names all inputs that can change it.
2. Every cache hit is schema/compiler/target/input verified.
3. An unchanged interface digest means dependents are semantically unaffected.
4. A changed interface always invalidates every dependent that observed it.
5. A body-only change never requires a dependent recompile if the interface is
   unchanged.
6. A target/backend change never reuses an incompatible artifact.
7. A cancelled or failed build never publishes a partial artifact.
8. Incremental output equals clean output for the same inputs.

## Failure and poison handling

- A corrupt cache entry is quarantined and recomputed.
- A verifier failure after a cache hit triggers one clean rebuild; a second
  failure is an internal compiler error.
- A dependency index that references a missing artifact is treated as a miss and
  repaired.
- A schema/version mismatch is a miss, never a compatibility shim.
- A poisoned build record is deleted, not trusted.

## Tests

- Edit matrix: each change class in the table has a test asserting exactly which
  stages rerun.
- Incremental-vs-clean equivalence: random edit sequences must produce identical
  artifacts and diagnostics.
- Cache corruption: flip a byte in CAS/manifest and assert rebuild/quarantine.
- Concurrency: parallel builds of the same units must deduplicate work and
  produce deterministic results.
- Multi-target: shared frontend, per-target backend, independent outputs.
- Watch: rapid edits, deletions, renames, header changes, watcher overflow.
- Reproducibility: path relocation, different worker counts, different cache
  states.
- Root separation: deleting `.cora-build` republishes identical outputs from
  `.cora-cache`; deleting `.cora-cache` recompiles without touching outputs
  until the next publish.

## Files

| File | Role | Status |
| --- | --- | --- |
| `include/cora/Incremental/QueryEngine.h` | Query memoization/invalidation | Proposed |
| `include/cora/Incremental/QueryKey.h` | Query identity | Proposed |
| `include/cora/Incremental/DependencyGraph.h` | Typed dependency edges | Proposed |
| `include/cora/Incremental/DirtySet.h` | Changed units and propagation | Proposed |
| `include/cora/Incremental/BuildIndex.h` | Persistent unit records | Proposed |
| `include/cora/Incremental/ChangeClass.h` | Edit classification | Proposed |
| `src/cora/Incremental/QueryEngine.cpp` | Query engine implementation | Proposed |
| `src/cora/Incremental/DependencyGraph.cpp` | Graph implementation | Proposed |
| `src/cora/Incremental/BuildIndex.cpp` | Index serialization | Proposed |
| `src/cora/Incremental/ChangeClass.cpp` | Classification implementation | Proposed |
| `tests/Cora/Incremental/` | Edit matrix/equivalence tests | Proposed |
