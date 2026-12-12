# Cora Compiler Cache — Implementation Plan for Agents

**Version:** 0.1.0 (adds SCC-based cyclic imports, durable commits, cache promotion, BLAKE3 hashing)
**Scope:** `source → lex → parse → AST → canonicalize → CIR → cache`. Sema consumes CIR (not in this plan). No backend.
**Explicit non-goals:** Sema, AIR, codegen, linker, runtime, output artifacts, remote caching, diagnostics caching.

---

## 0. Changes in This Version

This version establishes the v0.1.0 specification by integrating four core architectural updates:

1. **Cyclic imports via SCC grouping.** `ModuleResolver` runs Tarjan's algorithm on the module graph. `JobScheduler` schedules one job per SCC. `K_cir`, manifests, and CIR blobs are keyed at SCC granularity.
2. **Durable commits via directory fsync.** `CasStore::commit` fsyncs the destination directory on POSIX; on Windows, uses `MOVEFILE_WRITE_THROUGH`.
3. **Cache promotion and write-through.** Global cache hits are hardlinked or copied into the local cache. `--global-cache` writes misses to both caches.
4. **BLAKE3 cryptographic hashing.** Replaces SHA-256 across all content hashes, keys, and hint filenames with vendored C99/SIMD BLAKE3 (`BLAKE3/c`) using native domain-separated derivation (`blake3_hasher_init_derive_key`).

**Breaking changes from prior drafts:**

- `K_cir` context string is `"cora-k-cir-v1"`.
- Manifest `format_version` is `"cora-manifest-v1"`.
- Manifest stores `source_paths[]` and `source_hashes[]` instead of a single `source_path`/`source_hash`.
- Interface serialization and hashing (`iface_hash`) explicitly exclude function bodies (`block` nodes), guaranteeing that private or public function body edits do not invalidate dependent SCCs when signatures are unchanged.

---

## 1. Architecture Overview

### 1.1 Corrected Pipeline (with import pre-scan)

Cora follows the Zig ZIR model: the parser produces a canonicalized tree (CIR); Sema consumes CIR. Cyclic imports within an SCC are compiled together, matching Go and Zig semantics at the SCC level.

```
Source files
    │
    ▼
[Lex-only pass]  ← extracts use_decl, fast (no AST, no allocation of nodes)
    │
    ▼
Module graph  →  Tarjan's SCC  →  Condensation DAG
    │
    ▼
For each SCC in topological order:
    Source files of SCC
        │
        ▼
    Lexer → Tokens
        │
        ▼
    Parser → AST (in-memory, ephemeral)
        │
        ▼
    Canonicalize → serialize → CIR (typed tree, cacheable, one per SCC)
        │
        ▼
    [Cache lookup/store: content-addressed]
        │
        ▼
    [Sema consumes CIR → AIR]  ← OUT OF SCOPE
```

**Why lex-only first?** Computing `K_cir` requires `dep_iface_hashes`. Dep iface hashes require knowing which SCCs are dependencies, which requires the module graph, which requires knowing imports. A fast lex-only pass extracts imports without the cost of full parsing. On a 100-file project this is ≈1 ms/file in parallel.

### 1.2 Key Design Decisions

| #   | Decision                                                                         | Rationale                                                                                                          |
| --- | -------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------ |
| 1   | **CIR is a typed tree with `NodeKind`**                                          | Sema must walk it.                                                                                                 |
| 2   | **CIR preserves source order for ordered constructs**                            | Reordering changes semantics.                                                                                      |
| 3   | **SCC is the compilation unit**                                                  | Cycles cannot be cached independently; grouping matches Go/Zig.                                                    |
| 4   | **Interface section = syntactically visible signatures across all files in SCC** | Without Sema, visibility = syntactic `pub`; function bodies (`block`) are excluded from `.iface` and `iface_hash`. |
| 5   | **`iface_hash` is path-independent**                                             | Renaming a file does not invalidate dependents.                                                                    |
| 6   | **`K_cir` includes each file's `(path, content_hash)`**                          | Renaming a file does invalidate the SCC itself.                                                                    |
| 7   | **No `K_out`, `CodegenConfig`, `OutputArtifact`**                                | No backend.                                                                                                        |
| 8   | **No diagnostics caching**                                                       | Only parser errors exist; they are fatal.                                                                          |
| 9   | **`SyntacticConfig` = syntactic-only**                                           | Flags that affect parser output only.                                                                              |
| 10  | **Content-addressed blobs, key-addressed manifests**                             | Blobs dedupe; manifests commit atomically.                                                                         |
| 11  | **Deterministic canonicalization**                                               | All hashed bytes pass through `verify_canonical` (debug).                                                          |
| 12  | **Two-tier content hashing**                                                     | mtime/inode/size hints; timestamps never enter keys.                                                               |
| 13  | **`frontend_version_hash` = hash of compiler build**                             | Auto-computed at CMake configure time.                                                                             |
| 14  | **Directory fsync on POSIX; `MOVEFILE_WRITE_THROUGH` on Windows**                | Renames are durable.                                                                                               |
| 15  | **Promotion of global hits to local (hardlink or copy)**                         | CI and local builds share work.                                                                                    |
| 16  | **`--global-cache` = write-through**                                             | Populate global cache from CI producer jobs.                                                                       |
| 17  | **Binary manifests, versioned header**                                           | Unknown version = miss.                                                                                            |
| 18  | **BLAKE3 with domain separation**                                                | High-throughput SIMD hashing; 32-byte digests with `derive_key` contexts.                                          |

### 1.3 On-Disk Layout

```
.cora-cache/                       # local (project root)
├── m/                             # manifests, binary, key-addressed
│   └── <K_cir>.bin                # K_cir is per-SCC
├── c/                             # CIR blobs, content-addressed
│   ├── <cir_hash>.cir             # full CIR of an SCC
│   └── <iface_hash>.iface         # self-contained interface subset of an SCC
├── t/                             # staging (same filesystem)
└── h/                             # content-hash hints
    └── <path_blake3>.hint

~/.cora-cache/                     # global (mirrors local)
```

**Invariants:**

- All hash-named entries are lowercase BLAKE3 hex (64 chars, 32 raw bytes).
- All writes go through `t/` then `rename()`, then **fsync the destination directory**.
- Manifest commit is the **last** step. A manifest's presence implies its blobs' presence.
- Local cache is read first; global is fallback; promotion copies global→local on hit.

---

## 2. Module Resolution and SCC Grouping

### 2.1 Lex-Only Import Pre-Scan

```cpp
// include/Cora/Driver/ModuleResolver.h
namespace cora::driver {
struct ImportScan {
    std::vector<std::string> imports;   // module names, as written
    std::vector<std::string> errors;    // lexing errors (fatal)
};
ImportScan scan_imports(std::string_view source);
}
```

- Single linear pass over the token stream. Does not build nodes, does not allocate AST.
- Recognizes `use <path>;` at top level. Nested or conditional imports (if the language ever supports them) are recorded conservatively — safer to over-approximate the graph than to miss an edge.
- Errors (e.g., unterminated string) are recorded but do not abort the scan; the subsequent full parse will fail loudly.

### 2.2 Module Graph and Tarjan

```cpp
namespace cora::driver {

struct ModuleGraph {
    // Node i is the file at paths[i].
    std::vector<fs::path> paths;
    std::vector<std::vector<uint32_t>> edges;   // edges[i] = deps of i
};

struct Scc {
    std::vector<uint32_t> members;    // indices into ModuleGraph::paths; sorted
    std::vector<uint32_t> deps;       // indices of dependency SCCs (external edges only); sorted
    std::string module_name;          // SCC's canonical name: joined by "+" if multiple files
};

struct ModuleGraphResult {
    std::vector<Scc> sccs;            // topologically ordered (deps before dependents)
    std::unordered_map<fs::path, uint32_t> file_to_scc;
};

ModuleGraphResult analyze(const ModuleGraph &g);

}
```

- **Tarjan's algorithm** is used directly. Complexity O(V + E). Recursion depth is bounded by the number of files; for pathological large SCCs, use an iterative implementation.
- **Cycles are legal.** A single file that imports itself is rejected before Tarjan as a user error (`self_import`).
- **Condensation DAG** is built by adding an edge between SCCs for every inter-SCC module dependency.
- **Topological order** via reverse post-order on the condensation DAG; guarantees deps appear before dependents.
- Each `Scc` records `deps` as **external** edges only — edges internal to the SCC are dropped (they are resolved by co-compilation).
- `module_name` for a multi-file SCC is `"file1+file2+..."` in sorted order. This is used in diagnostics only, not in any hash.

### 2.3 SCC Semantics

- **One CIR per SCC.** All files in the SCC are parsed, canonicalized, and serialized together.
- **Interface is the union** of exported items from all files in the SCC.
- **Duplicate top-level exports within an SCC are an error** (e.g., two files both `pub fn foo`). Detected at AST→CIR and reported with both file locations.
- **Rename of one file changes `K_cir`** (because `K_cir` includes file paths) but **not `iface_hash`** (because interface items are keyed by qualified name). Dependents of the SCC do not recompile; the SCC itself does.
- **Adding or removing a file from an SCC** is equivalent to "the SCC changed" from dependents' perspective. Whether `iface_hash` changes depends on whether the exported set changed.

---

## 3. Key Model

All structured hashes use BLAKE3's domain-separation mode (`blake3_hasher_init_derive_key(context)`) with length-prefixed fields and little-endian integers. Raw file content hashes use standard unkeyed `blake3_hasher_init()`.

### 3.1 `K_cir` — Compilation Key (per SCC)

```
K_cir(SCC) = BLAKE3_DERIVE("cora-k-cir-v1",
    sorted([(relative_path, content_hash)            ||   // all files in SCC
            for each file in SCC])                   ||
    syntactic_config_hash                            ||
    frontend_version_hash                            ||
    target_triple                                    ||
    sorted(dep_iface_hashes)                         ||   // external SCCs only
    length-prefixed fields
)
```

`dep_iface_hashes` is a sorted list of `(scc_module_name, iface_hash)` pairs. It contains only external dependencies — internal edges within the SCC are excluded by construction.

### 3.2 `iface_hash`, `impl_hash`, `cir_hash`

```
iface_hash = BLAKE3_DERIVE("cora-iface-v1", canonical_serialize(InterfaceSection))
impl_hash  = BLAKE3_DERIVE("cora-impl-v1",  canonical_serialize(ImplementationSection))
cir_hash   = BLAKE3_DERIVE("cora-cir-v1",   file_table || iface_hash || impl_hash || header)
```

- `iface_hash` depends **only** on exported signatures, type declarations, and constants. Function body subtrees (`block` children of `fn_decl`) are excluded from `InterfaceSection` serialization and hashing, so changing any function's body (public or private) never changes `iface_hash`. File paths, node indices, and file ordering within the SCC are also excluded from `iface_hash`.
- `impl_hash` depends on the full implementation (all nodes including function bodies, all files). File paths appear in the file table, which is hashed into `cir_hash` but not `impl_hash` (`impl_hash` covers node data).
- `cir_hash` covers everything — it is the content hash of the `.cir` blob.

### 3.3 `SyntacticConfig` (enters `K_cir`)

```cpp
struct SyntacticConfig {
    std::vector<std::string> feature_gates;   // sorted, unique
    enum class ParseMode : uint8_t { Strict, Lenient };
    ParseMode parse_mode = ParseMode::Strict;
};
```

Only flags that change the parser output. Sema flags belong in a future `SemanticConfig` and are not part of `K_cir` in v0.1.0.

### 3.4 `frontend_version_hash`

Computed at CMake configure time:

```
frontend_version_hash = BLAKE3_DERIVE("cora-frontend-v1",
    git_commit_hash      ||   // or SOURCE_DATE_EPOCH
    build_config_string
)
```

Emitted into `CoraVersion.h`. Every compiler rebuild invalidates every cached CIR.

### 3.5 `content_hash` for source files

```
content_hash(path) =
    if hint matches (mtime, inode, size): return hint.hash
    h = BLAKE3(read(path))
    write_hint(path, {mtime, inode, size, h})   // via t/ + rename + fsync dir
    return h
```

There is one content hash per source file. No separate `resolved_content_hash` — preprocessing is deferred (see §13).

---

## 4. CIR Structure (Typed Tree, SCC-Granular)

### 4.1 Node Kinds

```cpp
// include/Cora/CIR/NodeKind.h
namespace cora::cir {
enum class NodeKind : uint16_t {
    module, fn_decl, type_decl, const_decl, use_decl,
    param, param_list, return_type, field, field_list, variant, variant_list,
    block, let_stmt, expr_stmt, assign_stmt, if_stmt, while_stmt, for_stmt,
    return_stmt, break_stmt, continue_stmt,
    binary_op, unary_op, call_expr, index_expr, field_access, cast_expr,
    if_expr, block_expr,
    ident, literal_int, literal_float, literal_string, literal_char,
    literal_bool, literal_unit,
    type_ref, path,
    _count
};
}
```

**Additive only.** New kinds are appended before `_count`. Reordering existing kinds changes hashes without invalidating caches — forbidden.

### 4.2 CIR Structure

```cpp
// include/Cora/CIR/CIR.h
namespace cora::cir {

struct FileEntry {
    std::string source_path;   // workspace-relative
};

struct Node {
    NodeKind kind;
    uint16_t file_id;          // index into CIR.files
    uint32_t span_offset;      // offset within files[file_id]
    uint32_t span_length;
    uint32_t first_child;      // UINT32_MAX if none
    uint32_t last_child;       // == first_child if no children
    uint32_t extra;            // UINT32_MAX if none
};

struct ExportedFunction {
    std::string qualified_name;
    uint16_t    file_id;
    uint32_t    decl_node;
    Hash        signature_hash;   // BLAKE3 of canonicalized signature subtree (excludes body block)
};

struct ExportedType {
    std::string qualified_name;
    uint16_t    file_id;
    uint32_t    decl_node;
    Hash        stable_type_hash;
};

struct ExportedConst {
    std::string qualified_name;
    uint16_t    file_id;
    uint32_t    decl_node;
};

struct InterfaceSection {
    std::vector<ExportedFunction> functions;   // sorted by qualified_name
    std::vector<ExportedType>     types;       // sorted
    std::vector<ExportedConst>    consts;      // sorted
};

struct ImplementationSection {
    std::vector<Node>      nodes;      // source-order across all files
    std::vector<uint32_t>  extra;
    std::vector<std::string> strings;  // interned; NFC-normalized
};

struct CIR {
    std::vector<FileEntry> files;      // sorted by source_path; file_id indexes this

    InterfaceSection      iface;
    ImplementationSection impl;

    // Metadata
    std::string target_triple;
    Hash        syntactic_config_hash;
    Hash        frontend_version_hash;
    std::vector<std::pair<std::string, Hash>> dependency_iface_hashes;  // sorted

    // Computed
    Hash        iface_hash;
    Hash        impl_hash;
    Hash        cir_hash;
};

}
```

### 4.3 Canonicalization Rules

`Canonicalize::verify_canonical` is a **verification pass**, not a reordering pass. The parser emits canonical form.

Rules enforced:

1. **Source order preserved.** Nodes appear in `impl.nodes` in parse order. Children of any node are contiguous and in source order.
2. **Files sorted by `source_path`.** The `files` vector is sorted before serialization. `file_id` refers to positions in this sorted array.
3. **Interface items sorted by `qualified_name`.** Ties broken by `file_id` (deterministic).
4. **Duplicate `qualified_name` in interface → error** (enforced at AST→CIR).
5. **Strings interned and NFC-normalized.** No duplicates in `impl.strings`.
6. **No absolute paths.** All `source_path` values are workspace-relative.
7. **No floats as parsed values.** `literal_float` stores the source text in `strings`.
8. **No pointers, no addresses, no session IDs.** Only `uint32_t` indices.
9. **Every referenced node index is in-bounds.** Every referenced `extra` index is in-bounds and not orphaned (checked in debug builds via mark pass).
10. **`file_id` of every node is in `[0, files.size())`.**

**Do not sort:** top-level declarations, parameters, statements, fields, or any in-file construct. Only files and interface items are sorted.

### 4.4 Binary Wire Format

```
[magic:u32 = "CIRB"] [version:u32 = 1]
[file_count:u32] [(path_len:u32, path_bytes)]*                 ← sorted
[iface_hash] [impl_hash] [cir_hash]
[target_triple] [syntactic_config_hash] [frontend_version_hash]
[dep_iface_hashes: count:u32, (name, hash)*]                   ← sorted
[interface_section]
[implementation_section]
```

- Unknown `version` → deserialize returns `nullopt`.
- All strings length-prefixed (`u32`), all hashes 32 raw bytes, all integers little-endian.
- `serialize_iface` compacts only the reachable declaration subtrees of exported items (excluding function `block` bodies) and strips `file_id`/span offsets so `.iface` bytes are strictly body-independent and path-independent.
- `iface_hash` is serialized even though it's derivable — it lets the reader verify without recomputing.

### 4.5 What Is Not in CIR

Deliberately excluded:

- Resolved types, symbol tables, diagnostics, inline-body separation, optimization hints, debug info.
- Any path information other than `files[].source_path`.
- Any ID that would change between sessions.

---

## 5. Manifest

### 5.1 Structure

```cpp
// include/Cora/Cache/Manifest.h
namespace cora::cache {
struct Manifest {
    std::string format_version = "cora-manifest-v1";
    std::string kind;                              // "cir"

    Hash key;                                      // K_cir (per SCC)

    std::vector<std::string> source_paths;         // sorted; all files in SCC
    std::vector<Hash>        source_hashes;        // parallel to source_paths

    Hash iface_hash;
    Hash impl_hash;
    Hash cir_hash;

    Hash syntactic_config_hash;
    Hash frontend_version_hash;
    std::string target;

    std::vector<std::pair<std::string, Hash>> deps;   // sorted; external SCCs

    uint64_t created_unix;                         // informational; not hashed
};
}
```

### 5.2 Wire Format

```
[magic:u32 = "CRM1"] [format_version_string]
[all fields, in declaration order, length-prefixed vectors]
```

Unknown `format_version` → `nullopt`.

---

## 6. CasStore (with Durable Commits and Promotion)

### 6.1 API

```cpp
// include/Cora/Cache/CasStore.h
namespace cora::cache {

struct CasStoreOptions {
    enum class Mode : uint8_t {
        Shared,        // read both; write local; promote on hit (default)
        WriteThrough,  // read both; write both; no promotion needed
        LocalOnly,     // read/write local only
        GlobalOnly,    // read/write global only
    };
    Mode mode = Mode::Shared;
    bool promote_on_hit = true;    // effective only in Shared mode
};

class CasStore {
public:
    CasStore(fs::path local_root, fs::path global_root, CasStoreOptions opts);

    // Content-addressed blobs (c/)
    std::optional<std::vector<uint8_t>> load_blob(const Hash&) const;
    bool has_blob(const Hash&) const;
    void store_blob(const Hash&, std::span<const uint8_t>);

    // Key-addressed manifests (m/)
    std::optional<Manifest> load_manifest(const Hash &key) const;
    void store_manifest(const Manifest&);
    void touch_manifest(const Hash &key) const;

    // Maintenance
    void collect_garbage(std::chrono::seconds max_age);

private:
    fs::path local_, global_;
    CasStoreOptions opts_;
    fs::path stage_file() const;
    void commit(const fs::path &staged, const fs::path &final);
    void promote_blob(const Hash&) const;         // best-effort
    void promote_manifest(const Hash&) const;     // best-effort
};
}
```

### 6.2 Directory fsync Helper

```cpp
// include/Cora/Support/Fsync.h
namespace cora::support {
void fsync_dir(const std::filesystem::path& dir);
}
```

- **POSIX:** `open(dir, O_RDONLY | O_DIRECTORY)`, `fsync(fd)`, `close(fd)`. Errors throw `CacheError`.
- **Windows:** no-op. `MoveFileExW(..., MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)` provides the durability guarantee at the rename site.

### 6.3 Commit Protocol

`CasStore::commit(staged, final)`:

1. Ensure `final`'s parent directory exists (create if needed; fsync the grandparent if created).
2. **POSIX:** `::rename(staged.c_str(), final.c_str())`. **Windows:** `MoveFileExW(staged, final, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)`.
3. **POSIX:** `fsync_dir(final.parent_path())`.

`store_blob(hash, data)`:

1. If already present locally (in `Shared`/`WriteThrough`/`LocalOnly`): return.
2. Stage to `t/<random>.tmp`; write; fsync the file.
3. `commit(staged, c/<hash>.<ext>)` — fsyncs `c/`.
4. If `WriteThrough`: also stage and commit into global (`global_/c/<hash>.<ext>`, fsync `global_/c/`).

`store_manifest(m)`:

1. If already present locally: return.
2. Stage; fsync; `commit(staged, m/<key>.bin)` — fsyncs `m/`.
3. If `WriteThrough`: also write to global (fsync `global_/m/`).

**Ordering invariant:** blobs are always committed before the manifest that references them.

### 6.4 Lookup with Promotion

`load_blob(hash)`:

1. If `LocalOnly` or `Shared` or `WriteThrough`: check `local_/c/<hash>.*`.
   - Hit: return.
2. If `Shared` or `WriteThrough` or `GlobalOnly`: check `global_/c/<hash>.*`.
   - Hit:
     - If mode == `Shared` and `promote_on_hit`: `promote_blob(hash)` — best-effort.
     - Return.
3. Miss: `nullopt`.

`promote_blob(hash)`:

1. If `local_/c/<hash>.*` already exists: return.
2. Try hardlink: `link(global_/c/<hash>.*, t/<random>.tmp)`. Requires same filesystem.
3. If hardlink fails (`EXDEV`, `EPERM`, `EMLINK`): copy `global_/c/<hash>.*` → `t/<random>.tmp`; fsync.
4. `commit(t/<random>.tmp, local_/c/<hash>.*)`.
5. On any failure: log a warning (throttled) and continue. Never fail the build due to promotion.

`load_manifest(key)`:

1. Check local. Hit: return.
2. Check global. Hit:
   - If `promote_on_hit` (`Shared` mode): promote manifest. **Before promoting**, promote every blob referenced by the manifest (`cir_hash`, `iface_hash`). This ensures that once the local manifest exists, its blobs exist too.
   - Return manifest.
3. Miss: `nullopt`.

**Blobs-before-manifest invariant holds during promotion.**

### 6.5 Promotion Hardlinking Caveat

Hardlinking from global to local means both entries share an inode. This is safe because content-addressed blobs are immutable. If either cache is cleaned, the other remains intact (the inode survives via the remaining link). Document this behavior in the user-facing docs.

---

## 7. File Structure

```
cora/
├── deps/
│   └── blake3/                       # Official BLAKE3 C + SIMD assembly
│       ├── blake3.h
│       ├── blake3.c
│       ├── blake3_dispatch.c
│       ├── blake3_portable.c
│       ├── blake3_neon.c
│       └── blake3_*_x86-64_*.{S,asm}
├── include/Cora/
│   ├── AST/
│   │   ├── Node.h
│   │   └── Parser.h
│   ├── Cache/
│   │   ├── Hash.h                    # BLAKE3 Hash + streaming Hasher
│   │   ├── HashCache.h
│   │   ├── CacheKey.h
│   │   ├── Manifest.h
│   │   ├── ManifestFormat.h
│   │   └── CasStore.h
│   ├── CIR/
│   │   ├── NodeKind.h
│   │   ├── CIR.h
│   │   ├── Canonicalize.h
│   │   ├── StableTypeHash.h
│   │   ├── Serializer.h
│   │   ├── AstToCir.h
│   │   └── InterfaceCache.h
│   ├── Driver/
│   │   ├── Compilation.h
│   │   ├── CompUnit.h
│   │   ├── JobScheduler.h
│   │   └── ModuleResolver.h          # includes Tarjan SCC
│   ├── Frontend/
│   │   ├── Token.h
│   │   └── Lexer.h
│   └── Support/
│       ├── Fsync.h                   # fsync_dir
│       ├── SourceManager.h
│       └── DiagnosticEngine.h
├── src/
│   ├── AST/Parser.cpp
│   ├── Cache/{Hash,HashCache,CacheKey,ManifestFormat,CasStore}.cpp
│   ├── CIR/{Canonicalize,StableTypeHash,Serializer,AstToCir,InterfaceCache}.cpp
│   ├── Driver/{Compilation,CompUnit,JobScheduler,ModuleResolver}.cpp
│   ├── Frontend/Lexer.cpp
│   └── Support/Fsync.cpp
├── tests/
│   ├── unit/
│   │   ├── hash_test.cpp
│   │   ├── manifest_format_test.cpp
│   │   ├── canonicalize_test.cpp
│   │   ├── cas_store_test.cpp
│   │   ├── fsync_test.cpp
│   │   ├── lexer_test.cpp
│   │   ├── parser_test.cpp
│   │   ├── ast_to_cir_test.cpp
│   │   ├── cir_serializer_test.cpp
│   │   ├── module_resolver_test.cpp   # Tarjan SCC tests
│   │   └── promotion_test.cpp
│   ├── cache_conformance/
│   │   ├── determinism_stress.cpp
│   │   ├── output_equivalence.cpp
│   │   ├── invalidation_matrix.cpp
│   │   ├── concurrency.cpp
│   │   ├── crash_recovery.cpp
│   │   └── gc_test.cpp
│   └── fixtures/
│       ├── single_fn/
│       ├── two_files/
│       ├── private_change/
│       ├── diamond/
│       └── cyclic/                    # a.cora ↔ b.cora
├── tools/cora/main.cpp
├── CMakeLists.txt
├── CoraVersion.h.in
└── PROGRESS.md
```

---

## 8. Implementation Phases

Phases are strictly ordered. Each agent implements one phase.

---

### Phase 0 — Scaffolding & Build

**Goal:** CMake build; vendor BLAKE3; `CoraVersion.h` generation; directory tree; `PROGRESS.md`; CI.

**Deliverables:**

- Vendor official `BLAKE3/c` files in `deps/blake3/` as static library `cora_blake3` (single-threaded, SIMD enabled, third-party warnings suppressed).
- `CMakeLists.txt` with `cora_blake3`, `libcora_cache`, `libcora_driver`, `cora`, test executables.
- `CoraVersion.h.in` with `@CORA_FRONTEND_VERSION_HASH@` substituted at configure time (computed as `BLAKE3_DERIVE("cora-frontend-v1", git_hash || build_config)`).
- Directory tree per §7 (empty `.cpp` files with `// TODO: Phase N`).
- `PROGRESS.md` checklist.
- `.gitignore` includes `.cora-cache/`.
- Fixtures as minimal Cora source:

  ```cora
  // single_fn/main.cora
  pub fn main() { }

  // two_files/main.cora
  use calc;
  pub fn main() { let x = calc::add(1, 2); }
  // two_files/calc.cora
  pub fn add(a: i32, b: i32) -> i32 { a + b }

  // private_change/main.cora   (imports calc as above)
  // private_change/calc.cora
  pub fn add(a: i32, b: i32) -> i32 { a + b }
  fn helper() { }

  // diamond/a.cora
  use b; use c;
  pub fn a() { b::b(); c::c(); }
  // diamond/b.cora
  use d;
  pub fn b() { d::d(); }
  // diamond/c.cora
  use d;
  pub fn c() { d::d(); }
  // diamond/d.cora
  pub fn d() { }

  // cyclic/a.cora
  use b;
  pub fn fa() { b::fb(); }
  // cyclic/b.cora
  use a;
  pub fn fb() { a::fa(); }
  ```

**Acceptance:**

- `cmake -B build && cmake --build build` succeeds.
- `ctest --test-dir build` succeeds.
- `cora --version` prints the frontend version hash.

---

### Phase 1 — Hash Primitives

**Goal:** `Hash` + streaming `Hasher` (BLAKE3) and `HashCache` (per-entry hint files).

**Prerequisites:** Phase 0.

**Deliverables:**

- `include/Cora/Cache/Hash.h` — `Hash` (32-byte BLAKE3 digest) + streaming `Hasher` (`blake3_hasher_init_derive_key`) + `std::hash<Hash>` specialization.
- `include/Cora/Cache/HashCache.h` — content-hash hint cache (`<path_blake3>.hint`).
- Hint file format (48 bytes): `[magic="CHNT"][version=1][mtime_sec:i64][mtime_nsec:i32][inode:u64][size:u64][hash:32]`.
- Writes go through `t/` + `rename` + `fsync_dir` (§6.2 helper, implemented in this phase).

**`include/Cora/Support/Fsync.h`** (implemented here, used throughout):

```cpp
namespace cora::support {
void fsync_dir(const std::filesystem::path&);
}
```

**Acceptance (`tests/unit/hash_test.cpp`, `hashcache_test.cpp`, `fsync_test.cpp`):**

- Official BLAKE3 test vectors (empty input, `"abc"`, multi-chunk > 1024 bytes, `derive_key` mode).
- Hex round-trip.
- `content_hash` stable; changes on content change; reverts on revert.
- Concurrent hint writes don't corrupt.
- **`fsync_test`:** instrument via `LD_PRELOAD`-style hook or `#ifdef CORA_TEST_FSYNC_HOOK` counter. Assert `fsync_dir` is called after every `rename`. On POSIX, verify the call sequence. On Windows, verify `MOVEFILE_WRITE_THROUGH` is passed.

---

### Phase 2 — Manifest Format

**Goal:** `Manifest` struct and binary format v1.

**Prerequisites:** Phase 1.

**Deliverables:**

- `include/Cora/Cache/Manifest.h` — struct from §5.1.
- `include/Cora/Cache/ManifestFormat.h` — `serialize`/`deserialize`.

**Acceptance:**

- Round-trip fully populated (multi-file, multi-dep) manifest.
- Round-trip minimal manifest.
- Corrupted bytes → `nullopt`.
- `format_version = "cora-manifest-v99"` → `nullopt`.
- Deterministic serialization.

---

### Phase 3 — CasStore (Durable, Promotable)

**Goal:** Content-addressed store with fsync durability and promotion.

**Prerequisites:** Phases 1, 2.

**Deliverables:**

- `include/Cora/Cache/CasStore.h` — API from §6.1.
- Implementation of commit protocol (§6.3) and promotion (§6.4).
- `CasStoreOptions` — modes from §6.1.
- `default_global_cache_path()` for platform (Linux/macOS/Windows per §12).

**Acceptance (`tests/unit/cas_store_test.cpp`, `promotion_test.cpp`):**

_Durability:_

- Simulated crash (skip manifest commit): no manifest; subsequent `load_manifest` returns `nullopt`.
- `fsync_dir` is called after every `commit` (via test hook).

_Promotion:_

- Store blob to global only. `load_blob` in `Shared` mode returns it and `local_/c/<hash>.cir` exists afterward.
- Same-filesystem: promoted file shares inode with global (hardlink). Verify via `stat.st_ino`.
- Cross-filesystem (simulate by making global a bind-mount or symlink to different fs): promoted file is a copy.
- `promote_on_hit = false`: global hit does not create local copy.
- Concurrent promotion (8 threads, same hash): all succeed; single file; correct content.
- Manifest promotion: after `load_manifest(key)` hits global, both manifest **and** its referenced blobs exist locally. Assert blobs exist before manifest.
- `WriteThrough` mode: `store_blob` writes to both local and global.

_Concurrency:_

- 8 processes promoting same blob: no corruption.

---

### Phase 4 — CIR Format

**Goal:** Typed-tree CIR per §4, canonicalization verifier, `StableTypeHash`, serializer.

**Prerequisites:** Phase 1.

**Deliverables:**

- `NodeKind.h`, `CIR.h`, `Canonicalize.h`, `StableTypeHash.h`, `Serializer.h`.
- `serialize_iface` compacts exported signature subtrees and excludes function `block` bodies so `.iface` bytes and `iface_hash` are invariant to function body edits.

**Acceptance (`canonicalize_test.cpp`, `cir_serializer_test.cpp`):**

- Valid hand-constructed CIR (single file, one function) passes `verify_canonical`.
- Hand-constructed CIR with two files: `files` sorted; `file_id`s in range.
- Interface items sorted; out-of-order → `verify_canonical` returns false.
- Duplicate `qualified_name` → error reported.
- Modifying a function's `block` body changes `hash_impl` while leaving `serialize_iface` bytes and `hash_iface` identical.
- Round-trip full CIR (multi-file) through serialize/deserialize.
- Version mismatch → `nullopt`.
- Determinism: 100 randomized-intern-order constructions produce identical `hash_full`.

---

### Phase 5 — Lexer, AST, Parser, AST→CIR

**Goal:** Frontend: lexer, in-memory AST, parser, and AST→CIR (single-file and multi-file SCC).

**Prerequisites:** Phase 4.

**Deliverables:**

- `Token.h`, `Lexer.h` / `.cpp`.
- `AST/Node.h`.
- `AST/Parser.h` / `.cpp`.
- `CIR/AstToCir.h` / `.cpp`.

**Grammar (v1):** `pub? fn`, `pub? type`, `pub? const`, `use`, `let`, `if`, `while`, `return`, expressions with precedence. Anything else is a parse error.

**AST→CIR for single-file and multi-file SCC:**

```cpp
CIR ast_to_cir(const std::vector<ast::AST>& asts,        // one per file
               const std::vector<std::string>& relative_paths,
               std::string_view target_triple,
               const SyntacticConfig&,
               const Hash &frontend_version_hash,
               std::span<const std::pair<std::string, Hash>> dep_iface_hashes);
```

- `asts` and `relative_paths` are parallel; sorted by path before serialization.
- Each AST's nodes are copied into `impl.nodes`, with `file_id` set to the file's index.
- Interface is aggregated from all files (excluding function `block` bodies from `signature_hash` and `iface_hash`).
- Duplicate qualified names across files → error.

**Acceptance:**

- Lexer: known token sequences; lexing errors reported.
- Parser: valid programs produce expected node shapes; invalid programs produce errors.
- Single-file AST→CIR: `pub fn main() {}` → one exported function named `main`.
- Private function → zero exports.
- **Interface body-invariance:** `pub fn main() {}` vs `pub fn main() { let x = 1; }` → identical `iface_hash`, different `impl_hash`.
- **Multi-file aggregation:** two files each with one export → interface has two functions, sorted by name.
- **Duplicate export:** two files both `pub fn foo()` → AST→CIR returns error.
- Determinism: 100 parses of the same source → identical hashes (with `CORA_DETERMINISM_STRESS=1`).

---

### Phase 6 — InterfaceCache and CacheKey

**Goal:** Session-scoped interface cache and key computation.

**Prerequisites:** Phases 3, 4, 5.

**Deliverables:**

- `CIR/InterfaceCache.h` — session-scoped map of `iface_hash → std::weak_ptr<const InterfaceSection>`.
- `Cache/CacheKey.h`:
  ```cpp
  Hash k_cir(std::span<const std::pair<std::string, Hash>> file_hashes,  // sorted; (path, hash)
             const SyntacticConfig&,
             Hash frontend_version_hash,
             std::string_view target_triple,
             std::span<const std::pair<std::string, Hash>> dep_iface_hashes);  // sorted
  ```

**Acceptance:**

- Flipping `SyntacticConfig` fields → `K_cir` changes.
- Changing one file's hash → `K_cir` changes.
- Reordering `file_hashes` input (same content) → **identical** `K_cir` (internal sort).
- Changing a dependency's `iface_hash` → `K_cir` changes.
- `K_cir` workspace-location-independent (run from two absolute paths → same key).

---

### Phase 7 — ModuleResolver (Tarjan) and Compilation

**Goal:** Build the module graph, compute SCCs via Tarjan, and orchestrate the pipeline.

**Prerequisites:** Phases 3, 5, 6.

**Deliverables:**

`ModuleResolver.h` per §2.1–§2.2.

`Compilation.h`:

```cpp
struct CompilationOptions {
    fs::path project_root;
    fs::path cache_local;
    fs::path cache_global;
    std::string target_triple;
    SyntacticConfig syntactic;
    Hash frontend_version_hash;
    cache::CasStoreOptions cache_opts;
};

class Compilation {
public:
    Compilation(CompilationOptions opts);
    void process_all(std::span<fs::path> roots);
    cache::CasStore& store();
    cir::InterfaceCache& interface_cache();
};
```

**Orchestration (`process_all`):**

1. **Scan.** For every input file and every transitively reachable file, run `scan_imports` in parallel via `JobScheduler` (Phase 8 will add the scheduler; Phase 7 may do it sequentially).
2. **Graph.** Build `ModuleGraph` from scan results. Reject self-imports with `self_import` error.
3. **Tarjan.** `analyze(graph)` → `sccs` in topological order.
4. **Per-SCC processing** (in topological order):
   - For each `dep` SCC (already processed), look up its manifest, get `iface_hash`. Collect `(scc_name, iface_hash)` pairs.
   - Compute `K_cir` from `(path, content_hash)` for each file in SCC + config + dep iface hashes.
   - Look up `m/<K_cir>.bin`:
     - **Hit:** `iface = iface_cache_.get_or_load(m.iface_hash, store_)`. If null → treat as miss. `touch_manifest(K_cir)`. Memoize `(K_cir, iface_hash)` for this SCC.
     - **Miss:** full parse of all files in SCC → AST per file → `ast_to_cir` → `serialize_full` → `store_blob(cir_hash, blob)` → `serialize_iface(...)` → `store_blob(iface_hash, ...)` → `store_manifest(...)`. Memoize.
5. Return.

**Parse errors in any file of the SCC** abort the whole SCC. No cache entry is written. The error references the specific file and span.

**Acceptance:**

`module_resolver_test.cpp`:

- Single file no imports → 1 SCC of size 1, no deps.
- Chain `a→b→c` → 3 SCCs, topological order `c, b, a`.
- Diamond → 4 SCCs (all size 1).
- Cycle `a↔b` → 1 SCC of size 2, no external deps.
- Mixed: `a→b`, `b↔c`, `b→d` → SCCs `{d}`, `{b,c}`, `{a}`; `{b,c}` depends on `{d}`; `{a}` depends on `{b,c}`.
- Self-import → error.

`compilation_test.cpp`:

- Cold build of `single_fn/main.cora` → miss; store populated; warm → hit.
- Cold build of `cyclic/` → one CIR; both files' exports present; manifest has both `source_paths`.
- Modify `cyclic/a.cora` body → SCC misses (`K_cir` changes); recompile.
- Modify `cyclic/a.cora` to no longer import `b` (cycle broken) → after next build: two SCCs `{a}`, `{b}`; both miss (their `K_cir`s changed); correct.
- **Cyclic interface stability:** change `cyclic/a.cora`'s `fa` body without changing signature → `iface_hash` unchanged → a synthetic dependent of the SCC hits.

---

### Phase 8 — JobScheduler (Parallel SCCs)

**Goal:** Schedule one job per SCC, in parallel, respecting the condensation DAG.

**Prerequisites:** Phase 7.

**Deliverables:**

- `JobScheduler.h` — dependency-aware thread pool.
- `Compilation::process_all` submits one job per SCC with prerequisites = jobs of the SCC's external deps.
- Import scanning (Phase 7 step 1) is also parallelized: one job per file, all independent.

**Acceptance (`concurrency.cpp`):**

- Two independent units compile in parallel (barrier-based assertion).
- Diamond: all four SCCs processed; consistent state.
- **Cycle:** `cyclic/` fixture compiles as one job; a dependency chain `d → {b,c} → a` schedules in topological order.
- 8 parallel `cora` processes on the same project: correct output, no corruption.
- Warm build of everything: all hits (no jobs run parse).

---

### Phase 9 — GC

**Goal:** Age-based garbage collection, safe with multi-file manifests.

**Prerequisites:** Phase 8.

**Deliverables:**

- `CasStore::collect_garbage(max_age)`:
  - Refcounts built from **all** manifest blobs (`iface_hash`, `cir_hash`).
  - Blob deletion only when refcount reaches zero.
  - `t/` cleanup for files older than 1 hour.
  - Same logic applied to both local and global roots independently.
- CLI: `cora cache gc [--max-age <duration>] [--global]`.

**Acceptance (`gc_test.cpp`):**

- Multi-file manifest: deleting the manifest deletes both `cir_hash` and `iface_hash` blobs.
- Two manifests share `iface_hash`: deleting one keeps the blob.
- Promotion interaction: a promoted blob has fresh local mtime and survives local GC.

---

### Phase 10 — Invalidation Matrix

**Goal:** Verify every edit type against real parsed CIRs, including cyclic fixtures.

**Prerequisites:** Phases 7–9.

**Deliverables:**

`invalidation_matrix.cpp`:

| Edit                                     | Expected `iface_hash(SCC)`                                 | Expected dependents                           |
| ---------------------------------------- | ---------------------------------------------------------- | --------------------------------------------- |
| Whitespace only in one file              | unchanged                                                  | hit                                           |
| Comment only                             | unchanged                                                  | hit                                           |
| Private non-inline body                  | unchanged                                                  | hit                                           |
| Add private function                     | unchanged                                                  | hit                                           |
| Public signature change                  | changed                                                    | recompile                                     |
| Add public function                      | changed                                                    | recompile                                     |
| Public body change (signature unchanged) | **unchanged** (bodies excluded from `.iface` — §3.2, §4.4) | hit                                           |
| Rename private type                      | unchanged                                                  | hit                                           |
| Rename file within SCC                   | **unchanged**                                              | hit (SCC recompiles)                          |
| Rename file across SCCs (move)           | old SCC loses member; new SCC gains member                 | both recompile; others may hit                |
| Break a cycle (remove import)            | both SCCs change                                           | all affected recompile                        |
| Add file to SCC (new import cycle)       | SCC grows; `iface_hash` changes iff exports changed        | dependents recompile iff `iface_hash` changed |
| Reorder top-level decls in source        | **unchanged** interface (sorted); impl hash changes        | hit (interface stable)                        |

**Caveat documented for future Sema work:** Excluding function bodies from `iface_hash` at the syntactic level relies on Cora having no implicit return-type inference on `pub fn` (all exported functions require explicit return types in the v1 grammar). When Sema and `comptime`/`inline` functions land, inline bodies will enter the semantic interface (`siface_hash`).

Cross-check: for each edit, also build from a cold cache; assert resulting hashes match the incremental build's.

---

### Phase 11 — Documentation & CLI

**Goal:** User docs and CLI commands.

**Deliverables:**

- `cora build <files...>` — main pipeline.
- `cora --version`, `cora --help`.
- `cora cache gc`, `cora cache clean [--global]`, `cora cache stats`.
- Flags:
  - `--global-cache` → `CasStoreOptions::Mode::WriteThrough`.
  - `--no-global-cache` → `LocalOnly`.
  - `--no-promote` → `promote_on_hit = false`.
- Env: `CORA_GLOBAL_CACHE=1` → `WriteThrough`.
- `README.md` documents:
  - Cyclic imports: supported, compiled per SCC.
  - Interface semantics: syntactic visibility with body-excluded signatures (explicit return types required on `pub fn`).
  - Parser errors are fatal; no CIR written.
  - Every compiler rebuild invalidates all cached CIR.
  - Global cache location per platform.
  - Promotion behavior: hardlink when possible, copy otherwise.

**Acceptance:**

- `cora --help` exits 0.
- `cora build cyclic/a.cora` succeeds; `cora cache stats` reports 1 entry.
- `--global-cache` writes to both; `cora cache clean --global && cora build` uses local only.
- `--no-promote` doesn't promote.
- Syntax error: exit non-zero, no cache write.

---

## 9. Cross-Cutting Requirements

1. No warnings under `-Wall -Wextra -Werror`.
2. `CORA_DETERMINISM_STRESS=1` builds pass on every fixture.
3. No direct writes to `m/`, `c/`, `h/` — always via `t/` + `rename` + `fsync_dir`.
4. Header guards or `#pragma once`.
5. Doc comments on public functions.
6. `CMakeLists.txt` updated.
7. `PROGRESS.md` updated.
8. All paths stored and hashed are workspace-relative.

---

## 10. Agent Prompt Template

```
You are implementing Phase N of the Cora compiler cache.

Read /path/to/IMPLEMENTATION_PLAN.md fully before starting.

Your task is Phase N: <title>.

Prerequisites: phases <list> are complete. Read their headers.

Deliverables: <paste the phase section from §8>

Rules:
- Modify only src/<phase dir>/, include/Cora/<phase dir>/, tests/<phase dir>/,
  CMakeLists.txt, PROGRESS.md.
- Do not pre-implement later phases.
- Do not add dependencies. C++20 stdlib + vendored BLAKE3 only.
- Run acceptance tests before declaring done. Fix implementation, not tests.
- Ambiguity: prefer §1.2 interpretations.

Report:
1. Files created/modified.
2. Acceptance tests: pass/fail per test.
3. Deviations and why.
4. Updated PROGRESS.md content.
```

---

## 11. Definition of Done

- [ ] Phases 0–11 pass.
- [ ] `tests/cache_conformance/` passes on Linux, macOS, and Windows.
- [ ] Cold build + 100 warm builds → byte-identical store state.
- [ ] Cold build of any single-edit project matches cold build of the edited project.
- [ ] Cyclic fixtures build, cache, and invalidate correctly.
- [ ] `fsync_dir` is called after every rename (verified by hook test).
- [ ] Promotion works across same- and different-filesystem caches.
- [ ] No stubs, no placeholder fixtures.
- [ ] README documents all limitations from §4.5.

---

## 12. Platform Details

### 12.1 Global Cache Path

| Platform | Path                                          |
| -------- | --------------------------------------------- |
| Linux    | `$XDG_CACHE_HOME/cora` or `$HOME/.cache/cora` |
| macOS    | `$HOME/Library/Caches/cora`                   |
| Windows  | `%LOCALAPPDATA%\cora\cache`                   |

`CasStore.cpp` provides `default_global_cache_path()`.

### 12.2 Windows Atomic + Durable Rename

```cpp
MoveFileExW(src, dst, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
```

`MOVEFILE_WRITE_THROUGH` guarantees the metadata change is flushed before return — no directory fsync needed.

### 12.3 `.gitignore`

Phase 0 adds `.cora-cache/` to the scaffold's root `.gitignore`. Document in README that projects using Cora should do the same.

---

## 13. Explicit Non-Goals

- Sema; codegen; linker; runtime.
- `K_out`, `CodegenConfig`, output artifacts.
- Diagnostics caching.
- Inline-body interface split (requires Sema).
- Per-function granularity.
- Preprocessing / `resolved_content_hash`.
- Remote cache.
- `cora vet`, `doc`, `fmt`.

Each has a designated slot in the design and can be added without format-invalidating changes.

---

_End of implementation plan._
