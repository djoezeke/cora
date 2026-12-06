# Content-addressed cache

> Status: **Partial**. The driver computes CIR cache keys and uses
> `ContentAddressedStorage` for verified reads and atomic writes. General
> stage/action caching, object-file reuse, artifact manifests beyond the
> current cache record, remote cache, GC, and corruption quarantine remain
> target design.

The cache is the mechanism that makes Cora's edit-compile loop fast without
making correctness optional. Every stage is content-addressed, every artifact is
verified, and every reuse is justified by a key that names all relevant inputs.

## Two caches

Cora uses two related caches:

| Cache | Maps | Stores |
| --- | --- | --- |
| **Action cache** | `StageKey` -> outputs | Manifest with output digests, diagnostics, dependency metadata |
| **Content-addressed storage (CAS)** | `ContentDigest` -> bytes | Immutable artifact bytes |

The action cache answers "have I done this exact work before?" The CAS answers
"give me the bytes with this digest." Artifacts can be shared between actions
when their bytes are identical.

Do not confuse them:

- a key is not a content digest;
- an artifact digest is not a trust decision;
- a manifest is not optional metadata. It is the proof that the bytes match the
  stage, schema, compiler, target, and inputs that produced them.

## Cache root and build root

Cora uses two separate generated roots. Their layout, ownership, and cleanup
rules are defined in [`structure.md`](structure.md).

| Root | Default | Contains | Lifecycle |
| --- | --- | --- | --- |
| Cache root | `.cora-cache/` | CAS bytes, action records, artifact manifests, interface/symbol/dep indexes, persistent build index, package archives, locks, cache logs | Verified and garbage-collected; safe to share, mirror, or delete |
| Build root | `.cora-build/` | Executables, libraries, objects, generated sources, dep-info, build manifests, test/benchmark reports, build logs, journal, temporary files | Materialized and published; cleaned by `cora clean` |

The cache is content-addressed and path-independent. The build root is a
logical, user-facing output tree. Objects and other intermediates may be
hard-linked or reflinked from CAS into `.cora-build`, but the CAS entry remains
the canonical, verified copy. The cache service never writes user-visible
outputs, and the publisher never treats `.cora-build` as a cache.

Keeping the roots separate is what makes `cora cache gc`, `cora clean`, shared
CI caches, read-only caches, and atomic publication independent operations.

## Stage keys

```text
StageKey = SHA-256(
    "cora.cache.v1\0"
    || stage_name              || "\0"
    || stage_schema            || "\0"
    || compiler_version        || "\0"
    || language_edition        || "\0"
    || target_scope_digest     || "\0"
    || backend_digest          || "\0"
    || profile_digest          || "\0"
    || options_digest          || "\0"
    || dependency_manifest     || "\0"
    || input_digest_1 || "\0" || ... || input_digest_n
)
```

Rules:

- Fields are length-prefixed or separator-escaped so concatenation is
  unambiguous.
- A stage that ignores the target uses a fixed `target_scope_digest`; a stage
  that depends on the data model or ABI includes the target descriptor digest.
- The compiler version string is not enough. The key also includes the stage
  schema and, for backends, the backend/plugin version.
- Inputs are sorted canonically (by role, then digest) and duplicates are
  removed.
- Dependency interfaces are represented by their interface digests, never by
  source paths or timestamps.
- A key never contains an absolute path, wall-clock time, user name, host name,
  or process id.

### `StageKey` struct

```cpp
struct StageKey {
    StageId stage;
    std::uint32_t schema = 0;
    core::Digest target_scope;
    core::Digest options;
    std::vector<core::Digest> inputs;
    std::vector<core::Digest> dependencies;
    core::Digest digest; // computed canonical key

    static StageKey compute(const StageKeyInput &input);
};
```

### Inputs by stage

See the table in [`pipeline.md`](pipeline.md#cache-boundaries). The important
rule is that an input is included if and only if changing it can change the
artifact or diagnostics. When in doubt, include it; a false invalidation is a
performance bug, a missing input is a correctness bug.

## Artifact manifests

```cpp
struct ArtifactManifest {
    std::uint32_t schema = 1;
    StageId stage;
    StageKey key;
    core::Digest content_digest;   // SHA-256 of bytes
    std::uint64_t size = 0;
    std::string media_type;        // application/x-cora-cir, application/wasm, ...
    std::string producer;          // stage component name
    std::string producer_version;
    std::string compiler_version;
    std::string language_edition;
    TargetTriple target;           // empty for target-independent
    std::string backend;
    std::vector<core::Digest> dependency_interfaces;
    std::vector<core::Digest> inputs;
    VerificationRecord verification;
    std::vector<Diagnostic> diagnostics; // for negative artifacts
    bool succeeded = true;
    std::uint64_t created_at = 0;  // excluded from manifest digest
};
```

`ArtifactManifest::canonicalDigest()` excludes `created_at`, absolute paths, and
local statistics. The manifest is stored as canonical JSON for debuggability and
as a compact binary record for performance; both encode the same fields.

`VerificationRecord` records the verifier name, version, result, and the digest
of the verified bytes. A manifest without a successful verification record is
not eligible for reuse by the default policy.

## Directory layout

```text
.cora-cache/
  v1/
    cas/
      sha256/
        <2 hex>/<62 hex>          # artifact bytes for every stage
    actions/
      <2 hex>/<62 hex>.json       # StageKey -> ActionRecord
    manifests/
      <2 hex>/<62 hex>.json       # content digest -> ArtifactManifest
    interfaces/
      <target-digest>/<2 hex>/... # optional interface summary index
    symbols/
      <object-digest>.json        # symbol address manifests
    deps/
      <unit-digest>.json          # dep-info and header closure
    index/
      units/<unit-key>.json       # persistent build index
      plans/<plan-digest>.json
    packages/
      index/<registry>/...        # resolved package metadata
      archives/sha256/<2 hex>/<62 hex>
      sources/<package-digest>/   # unpacked, verified dependencies
    locks/
      <2 hex>/<62 hex>.lock
    tmp/
      <build-id>/<random>
    trash/
    log/
      events-<build-id>.jsonl
    index.json                    # cache format version and policy
```

The cache root is `.cora-cache/` by default and is relocatable with
`--cache-dir` or `CORA_CACHE_DIR`. The on-disk layout is an implementation
detail of the cache service. The public contract is `lookup`, `read`, `put`,
`verify`, `gc`, and `stats`.

The cache does **not** contain:

- authored source files that are authoritative in the workspace (verified
  dependency sources are cached under `packages/sources/`);
- final executables, libraries, or documentation as user-visible paths;
- build journals, test reports, or benchmark reports;
- any entry keyed by an absolute path or wall-clock time.

Those belong in `.cora-build/`, except source files, which belong in the source
tree. See [`structure.md`](structure.md#cache-and-build-roots) for the full
ownership table.

Object files and other intermediate artifacts are written to `tmp/` while a
task is running. They become reusable cache entries only after the task
succeeds, the bytes are verified, and the artifact and action manifests are
published atomically. An interrupted or failed task leaves no valid hit; stale
temporary files are removed by the cache janitor. `.cora-build/` may contain a
materialized copy of an object for inspection or linking, but that copy is not
the canonical cache entry.

## Write protocol

Publication is atomic and crash-safe:

1. Compute the content digest of the bytes.
2. Verify the artifact with the stage verifier.
3. Write bytes to a temporary file in `tmp/` on the same filesystem.
4. Flush and fsync the file.
5. Atomically rename to `cas/sha256/<prefix>/<digest>`.
6. Write the manifest to a temporary file, fsync, and atomically rename into
   `manifests/`.
7. Write the action record to a temporary file, fsync, and atomically rename
   into `actions/`.
8. Emit `artifact.published`.

If the final path already exists:

- compare the size and digest; identical content is a successful put;
- different content for the same digest is a catastrophic corruption error;
  quarantine the existing entry and fail the build rather than choosing one.

Readers never observe a partial file because they only open the final path after
the rename. A stale temp file is cleaned by the janitor.

## Read protocol

1. Compute the `StageKey`.
2. Read the action record. If absent, miss.
3. Validate the action record schema, key, compiler version, and dependency
   digests.
4. Read the artifact manifest. If absent, miss and optionally remove the stale
   action record.
5. Validate the manifest fields and verification record.
6. Read the content bytes. If absent, miss.
7. Verify size and digest. With `--cache-verify=full`, re-hash the bytes; with
   `fast`, trust the manifest only when the filesystem metadata is unchanged
   since publication.
8. Run the stage verifier only if the artifact's verification record is missing
   or the policy requires re-verification.
9. Return the artifact and emit `stage.hit`.

A corrupt entry is never returned. It is quarantined under `trash/` with a
diagnostic record (content digest, expected/actual size/hash, timestamp) and the
stage is recomputed.

## Negative caching

Failures are cacheable when they are deterministic:

- parse errors;
- semantic errors;
- borrow-check failures;
- backend capability failures;
- C header import errors;
- link failures with a stable cause.

A negative artifact contains diagnostics and a stable failure code, not partial
bytes. It is valid only for the same key/schema/compiler/target. It is
invalidated by any input change, including a compiler upgrade.

Non-deterministic failures (I/O error, out-of-memory, interrupted process,
internal compiler error) are never cached.

## Namespaces and policy

Proposed namespaces:

```cpp
enum class CacheNamespace {
    Configure, BuildScript, Source, Tokens, AST, TestIndex, CIR, Interface,
    Comptime, Mono, AIR, Safety, AIROpt, MIR, Codegen, Link, Publish, CHeader,
    CImport, Diagnostics, Object, Package, Manifest, TestResult, Temporary
};
```

`Configure` caches the manifest/lockfile/target matrix decision. `BuildScript`
caches the deterministic result of evaluating `build.cora` and the outputs of
declared custom steps, keyed separately by their declared inputs and tool
identity. `Package` caches registry metadata, package archives, and unpacked
dependency sources. `TestIndex` caches the AST discovery result; changes to a
filter, tag selection, or shard do not invalidate it. Production CIR caches the
target-independent test entries and wrapper bodies. The harness CIR is a
separate target-specific entry keyed by the target layout and the complete
sorted test set. Test and benchmark compilation uses the ordinary stage
namespaces. Execution results are not cache entries by default; `TestResult` is
used only for an explicitly hermetic target with `--cache-test-results`.

Policies:

| Policy | Behavior |
| --- | --- |
| `Enabled` | Read and write. |
| `ReadOnly` | Read existing entries; never write. Useful for shared CI caches. |
| `Disabled` | No reads or writes; still computes keys for logs. |
| `Populate` | Write only; used to warm a remote/shared cache. |

CLI:

```text
--cache=on|off|readonly|populate
--cache-dir PATH                 # default: <workspace>/.cora-cache
--no-cache                       # alias for --cache=off
--build-dir PATH                 # default: <workspace>/.cora-build
--cache-verify=fast|full
--cache-remote URL
--cache-stats
cora cache stats|verify|gc|clean|export|import
cora clean                       # remove owned .cora-build outputs
cora clean --all                 # remove .cora-build and .cora-cache
```

`CORA_CACHE_DIR` and `CORA_BUILD_DIR` are the environment fallbacks. A cache
directory may be read-only or shared; a build directory must be writable and on
the destination filesystem for atomic publication.

## Garbage collection

GC is mark-and-sweep with explicit roots:

- roots: build index entries, recent action records, pinned artifacts, and
  manifests referenced by live `.cora-build` output trees;
- marks: follow action manifests -> content digests -> dependency manifests;
- sweep: remove unreferenced CAS/manifest/action entries older than a grace
  period;
- never delete a file that a running build is reading; use leases/locks;
- `--dry-run` reports bytes and counts before deleting;
- `cora cache verify` re-hashes every entry and quarantines corrupt ones;
- `cora cache clean` removes all cache data but not user outputs.

Age-based eviction is a second policy on top of reachability. The cache records
last access time in a side index (not in the content-addressed artifact), so
changing access time never changes an artifact digest.

## Concurrency and cross-process safety

- A per-key lock file prevents duplicate expensive work across processes.
- Writers use temp files and atomic rename; readers are lock-free for existing
  content.
- A process that loses the lock race waits for the winner's manifest, then reads
  the artifact; it does not recompute.
- Lock files contain owner pid, build id, and timestamp for stale-lock recovery.
- The janitor only removes locks/temp files older than a configured threshold
  and only when the owner is not alive (best effort on Windows).
- Cache operations never hold a global lock while running a compiler stage.

## Remote cache

```cpp
class RemoteCache {
public:
    virtual std::optional<ArtifactManifest> getManifest(const StageKey &key) = 0;
    virtual std::optional<std::vector<std::uint8_t>> getContent(
        const core::Digest &digest) = 0;
    virtual bool put(const ArtifactManifest &manifest,
                     const std::vector<std::uint8_t> &bytes) = 0;
};
```

The remote cache is content-addressed and untrusted by default:

- every byte is verified against its digest;
- every manifest is verified against the local schema/compiler policy;
- a remote hit still runs the stage verifier when policy requires it;
- network failures degrade to a local miss, never to a wrong result;
- authentication/authorization is a transport concern, not the integrity check.

## Security and trust

- A cache entry is data, not code. Deserialization is bounds-checked; no
  executable format is loaded as trusted code.
- Plugin/backend artifacts are verified with the same content digest and the
  backend's own verifier.
- A malicious cache can cause a denial of service or a failed build, but it must
  not cause a silent miscompile. The manifest and verifier are the line of
  defense.
- Cache paths are not used as shell input. Linker commands are built from
  structured arguments, not string concatenation.
- Shared caches should be treated as untrusted unless the deployment explicitly
  trusts their writers.

## Metrics

`CacheStats` records per-namespace hits, misses, negative hits, bytes read,
bytes written, verification time, evictions, and corruption events. Statistics
are exported to the event log and `cora cache stats`. They never affect an
artifact's digest.

## Files

| File | Role | Status |
| --- | --- | --- |
| `include/cora/Cache/ContentAddressedStorage.h` | CAS API/namespaces/policy | Present |
| `include/cora/Cache/CacheKey.h` | Key aliases | Present |
| `include/cora/Cache/ObjectCache.h` | Object cache | Present |
| `src/cora/Cache/ContentAddressedStorage.cpp` | CAS implementation | Present |
| `src/cora/Cache/ObjectCache.cpp` | Object cache implementation | Present |
| `include/cora/Cache/StageKey.h` | Canonical stage key | Proposed |
| `include/cora/Cache/ArtifactManifest.h` | Manifest and verification record | Proposed |
| `include/cora/Cache/ActionCache.h` | Action records and lookup | Proposed |
| `include/cora/Cache/RemoteCache.h` | Remote cache interface | Proposed |
| `include/cora/Cache/CacheGc.h` | Mark/sweep/verify | Proposed |
| `src/cora/Cache/StageKey.cpp` | Key derivation | Proposed |
| `src/cora/Cache/ArtifactManifest.cpp` | Canonical manifest encoding | Proposed |
| `src/cora/Cache/ActionCache.cpp` | Action cache implementation | Proposed |
| `src/cora/Cache/CacheGc.cpp` | GC implementation | Proposed |
| `tests/Cora/Cache/` | Hit/miss/corruption/reproducibility tests | Proposed |
