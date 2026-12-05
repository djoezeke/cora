# Source management and the module graph

> Status: **Partial**. `SourceManager`, `SourceFile`, `FileID`, `SourceSpan`,
> and `Digest` are implemented. `ModuleNode`, `ModuleGraph`, and
> `ModuleResolver` are placeholders; the import graph, package resolution, C
> header units, and file watcher are proposed.

The source stage turns a build plan into immutable source snapshots and a
verified module graph. It is the only stage allowed to read files from disk.
Every later stage receives bytes, `FileID`s, spans, and content digests.

## Source model

```cpp
// Present, simplified.
using FileID = std::uint32_t;
constexpr FileID INVALID_FILE_ID = 0;

struct SourceSpan {
    FileID file_id = INVALID_FILE_ID;
    std::uint32_t start_offset = 0; // inclusive byte offset
    std::uint32_t end_offset = 0;   // exclusive byte offset
    bool is_valid() const;
    std::uint32_t length() const;
};

struct LineCol { std::uint32_t line; std::uint32_t column; };
struct Utf8Location { std::uint32_t line; std::uint32_t column; };
struct Utf16Location { std::uint32_t line; std::uint32_t column; };
```

`SourceFile` is immutable. It owns a path, content bytes, a lazily built
line-offset table, and a content digest. `FileID` is stable for the lifetime of
a session; editing a virtual file replaces its content but keeps its `FileID`
so incremental clients can keep spans meaningful.

`SourceSpan` addresses bytes, not Unicode scalar values. Diagnostics resolve a
span to UTF-8 and UTF-16 locations only at the edge (human output and LSP).
This keeps the compiler independent of source encoding details and avoids
converting every token.

Proposed snapshot struct:

```cpp
struct SourceSnapshot {
    FileID file;
    core::Digest digest;
    std::uint64_t size = 0;
    std::string canonical_path;     // path remapped for determinism
    std::string display_path;       // original path for diagnostics
    SourceKind kind;                // Cora, CHeader, Generated, Virtual
    std::uint64_t mtime_ns = 0;     // watch-mode hint only, never hashed
};
```

The digest is the identity that matters. `mtime_ns` and inode numbers are
hints for skipping a read; they are never sufficient to prove that a file is
unchanged.

## Module identity

A module is a source unit with a canonical identity that is stable across
builds and independent of absolute paths.

```cpp
struct ModuleId {
    PackageId package;
    core::Digest logical_path_digest; // canonical package-relative path
};

enum class ModuleKind : std::uint8_t {
    Source,       // Cora source file
    CHeader,      // imported C declaration unit
    InlineC,      // explicit C fragment / generated declaration unit
    Generated,    // build-generated Cora source
    Virtual,      // test, REPL, or LSP buffer
};

struct ModuleNode {
    ModuleId id;
    ModuleKind kind = ModuleKind::Source;
    SourceSnapshot source;
    std::vector<ImportEdge> imports;
    std::vector<ModuleId> imported_by;
    TargetScope scope = TargetScope::Independent;
    bool is_entry = false;
};

struct ImportEdge {
    ModuleId from;
    ModuleId to;
    ImportKind kind;       // Path, Package, CHeader, Builtin, Conditional
    core::SourceSpan span; // import site
    std::string alias;     // optional `as` name
    std::uint32_t flags = 0;
};
```

`ModuleGraph` is a directed graph plus a topological order of strongly connected
components. It rejects import cycles that are not allowed by the language and
reports the import chain, not just a file name.

## Resolution order

`ModuleResolver` is deterministic and target-aware:

1. Resolve the package from the workspace graph and lockfile.
2. Resolve package-relative module paths (`import "garden::veg";`).
3. Resolve workspace-relative paths with an explicit root marker.
4. Resolve standard-library modules from the active target's sysroot.
5. Resolve C headers through the C include search path, after applying the
   target's predefined macros and the manifest/CLI `-I` and `-D` flags.
6. Resolve built-in modules (`std`, `core`, `libc`, `cora`) from the toolchain
   sysroot (`builtin/` and `lib/` installed under `share/cora/sysroot/`), never
   from the current working directory. A project cannot shadow a builtin with a
   package of the same name; see [`structure.md`](structure.md#builtins).

The resolver records every candidate path it searched and why it rejected it.
That list becomes part of the diagnostics and the resolution cache key. A
missing import is a deterministic error even if another path could have matched;
implicit "search the current directory" is not allowed.

## C header units

`import <stdio.h>;` and `import c "project/api.h";` create `CImportUnit` nodes,
not text splices. The C import stage (see [`c-interop.md`](c-interop.md)):

- locates and preprocesses the header closure;
- parses declarations into a C translation unit;
- maps them into CIR declarations in a synthetic module;
- records the preprocessed token digest, include closure, defines, target
  sysroot, and importer version as the cache key.

C header nodes participate in the same graph as Cora modules. A Cora module that
imports a C header can be analyzed without re-reading the header on a cache hit.

## Import cycles

The language distinguishes three cases:

| Case | Behavior |
| --- | --- |
| Cora module cycle | Error; report the full cycle with spans. |
| C header include cycle | Allowed; the preprocessor include guard handles it. |
| Generated/conditional edge | Error unless the edge carries an explicit `allow_cycle` marker used by tooling. |

The graph stores SCCs and a stable topological order even when a cycle is
diagnosed, so downstream stages can still analyze every acyclic part and report
multiple errors instead of stopping at the first one.

## Process

Source/module resolution process:

1. The planner supplies package roots, target specs, include paths, defines,
   and a previous `ModuleGraph` if one exists.
2. For each requested entry point, load the file snapshot (or reuse a cached
   snapshot whose digest and metadata still match).
3. Lex a lightweight import pre-scan to find imports without running the full
   parser. The pre-scan is error-tolerant and never performs macro expansion
   for Cora imports.
4. Resolve each import to a `ModuleId` or a `CImportUnit`.
5. Enqueue newly discovered modules until the closure is complete.
6. Build the SCC/topological order.
7. Validate that every imported module has a compatible language edition and
   target scope.
8. Publish the module graph digest and emit `module.resolved` events.
9. Hand each file to the lexer stage; hand each C header to the C importer.

Parallelism:

- File loads and import pre-scans run in parallel.
- Graph mutation is serialized by the source service, or done in a
  single-writer/sharded structure with deterministic merge.
- A module is only released to lexing after its own import list is resolved; its
  dependencies may still be lexing.

## Incrementality

On a change event:

1. Compute the new source digest.
2. If unchanged, discard the event.
3. Mark the `ModuleNode` dirty.
4. Re-run import pre-scan only for the dirty file. If the import set is
   unchanged, preserve the graph edges.
5. If an import target changed identity or disappeared, mark the importing unit
   dirty and propagate interface invalidation.
6. If a C header closure changed, mark only consumers of that header.
7. If the graph shape changed, recompute SCC/topological order and revalidate
   the affected suffix.

A deleted file removes its node and marks every importer dirty. A renamed file
is a delete plus an add; identity is by logical path and package, never by
inode.

## Verification

The source/module verifier checks:

- every `file_id` is in range and not `INVALID_FILE_ID`;
- every span satisfies `start <= end <= file.size()`;
- every `ModuleId` is registered;
- every `ImportEdge` endpoint exists;
- the graph's stored SCC order is a valid topological order of the condensation;
- every entry point is reachable from the plan;
- no module appears twice with different source digests.

A failed source verifier is an internal error or an I/O error, never a cache
hit. The affected build unit fails and the diagnostic includes the module path
and the import chain.

## Cache keys

| Artifact | Key inputs |
| --- | --- |
| Source snapshot | canonical path digest, source bytes digest, source kind |
| Module graph node | source digest, language edition, target `cfg` digest, import resolution inputs |
| C header closure | preprocessed token digest, include path list, define set, sysroot, target, importer version |

The module graph itself is a session artifact and can be serialized for a
persistent build index. It is not reused if any node's source digest or
resolution context differs.

## Events

The source service emits:

- `source.discovered` -- a new module or header was found.
- `source.loaded` -- bytes were read and digested.
- `source.changed` -- an existing file's digest changed.
- `source.invalidated` -- a module or its dependents must be re-analyzed.
- `module.resolved` -- an import edge was bound.
- `module.cycle` -- a cycle was diagnosed.
- `module.graph.updated` -- the topological order changed.

## Files

| File | Role | Status |
| --- | --- | --- |
| `include/cora/Core/SourceLocation.h` | `FileID`, `SourceSpan`, line/column types | Present |
| `include/cora/Core/SourceFile.h` | Immutable source buffer and line table | Present |
| `include/cora/Core/SourceManager.h` | Thread-safe file registry | Present |
| `include/cora/Core/Digest.h` | Content digest and hasher | Present |
| `include/cora/Core/SHA256.h` | SHA-256 primitive | Present |
| `include/cora/Core/FileHash.h` | File hashing helper | Present |
| `include/cora/Core/ModuleNode.h` | Module identity and metadata | Placeholder |
| `include/cora/Core/ModuleGraph.h` | Graph, SCC, topological order | Placeholder |
| `include/cora/Core/ModuleResolver.h` | Import/package/C-header resolution | Placeholder |
| `src/cora/Core/SourceManager.cpp` | Source manager implementation | Present |
| `src/cora/Core/SourceLocation.cpp` | Span helpers | Present |
| `src/cora/Core/Digest.cpp` | Digest implementation | Present |
| `src/cora/Core/SHA256.cpp` | SHA-256 implementation | Present |
| `src/cora/Core/FileHash.cpp` | File hashing helper | Present |
| `src/cora/Core/ModuleGraph.cpp` | Graph implementation | Proposed |
| `src/cora/Core/ModuleResolver.cpp` | Resolution implementation | Proposed |
| `src/cora/Core/FileWatcher.cpp` | Debounced watch events | Proposed |

Tests live under `tests/Cora/Core/` and `tests/Cora/Parser/` for the current
components; module-graph and watcher tests are proposed.
