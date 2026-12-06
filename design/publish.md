# Publishing, packaging, and the output tree

> Status: **Proposed**. The current driver does not publish a build output tree
> or a build manifest. The `cora package` design is not implemented.

Publishing is stage S14. It takes verified artifacts from the cache and turns
them into the user-visible output tree: executables, libraries, WebAssembly
modules, generated C, headers, documentation, dep-info, and a build manifest.
Publishing is where the compiler stops being a collection of stage results and
becomes a reproducible build product.

Publishing never produces compiler semantics. It does not lower IR, resolve
symbols, or repair a partial artifact. If an input is missing or unverified, the
build fails before publishing.

## Contract

```text
verified BuildPlan + artifacts + artifact manifests + output policy
        |
        v
Publisher
  - validate output plan
  - acquire output locks
  - write temp files on the destination filesystem
  - fsync and atomically rename
  - write build manifest and dep-info
  - update action-cache output roots
        |
        +--> output tree (per target/profile/backend)
        +--> build manifest (canonical, digest-addressed)
        +--> optional package archive / install tree
        +--> publication diagnostics
```

The publisher is the only component allowed to write user-visible output
paths. Backends, linkers, and generators return bytes or artifact references;
they never write the final path directly.

## Output plan

```cpp
enum class OutputKind : std::uint8_t {
    Executable, StaticLibrary, SharedLibrary, WasmModule, Object,
    CSource, LlvmIr, LlvmBitcode, Header, Documentation, DepInfo,
    BuildManifest, PackageArchive, Metadata
};

struct OutputEntry {
    OutputKind kind;
    std::string logical_name;          // stable, portable name
    std::filesystem::path relative_path; // below the output root
    core::Digest artifact;             // CAS content
    std::uint32_t mode = 0644;         // permission bits before umask
    bool executable = false;
    bool optional = false;
    std::string target;                // empty for target-independent output
    std::string backend;
    std::string install_component;     // optional packaging component
};

struct OutputPlan {
    BuildId build;
    std::filesystem::path output_root;
    std::vector<OutputEntry> entries;
    PublishPolicy policy;
    core::Digest digest() const;
};
```

`OutputPlan::digest()` is computed from the canonical entry list and policy,
never from absolute paths. It is the publish action key.

## Default output layout

The default build root is `.cora-build/` at the workspace root. The cache root
is `.cora-cache/`; it is a separate directory and never nested inside the build
tree. See [`structure.md`](structure.md) for the ownership contract.

```text
.cora-build/
  <target-triple>/
    <profile>/
      bin/
        <name>[.exe]
      lib/
        lib<name>.a
        lib<name>.so | <name>.dylib | <name>.dll
      wasm/
        <name>.wasm
      c/
        <name>.c
      include/
        <name>.h
      doc/
        <name>/
      obj/<backend>/
        <unit>.o
      dep/
        <unit>.d
      manifest/
        build.json
        build.sha256
        plan.json
  package/
    <name>-<version>.tar.zst
  reports/
    test/
    bench/
  logs/
  journal/
  tmp/
  lock
  owned.json
```

Rules:

- Target triple and profile are always path components. The same logical name
  in two targets or profiles never collides.
- Backend is a path component when it can collide with another backend for the
  same target/profile.
- Object/intermediate outputs are implementation details and may be redirected
  outside the user output directory, but they still live under the build root by
  default.
- `bin/`, `lib/`, `include/`, and `doc/` are stable user-facing locations within
  a target/profile.
- The build manifest is always emitted unless `--no-manifest` is explicit.
- The layout is a policy; the publisher validates that every relative path is
  below the output root after normalization.
- `--build-dir` relocates the entire build root. The publisher writes temporary
  files in the destination directory so atomic rename stays on one filesystem.

## Build manifest

The build manifest is the proof of what was built and from which inputs:

```cpp
struct BuildManifest {
    std::uint32_t schema = 1;
    BuildId build;
    core::Digest plan_digest;
    std::string compiler_version;
    std::string language_edition;
    std::vector<TargetManifestEntry> targets;
    std::vector<OutputRecord> outputs;
    std::vector<InputRecord> inputs;
    std::vector<DependencyRecord> dependencies;
    std::vector<DiagnosticSummary> diagnostics;
    PublishPolicy policy;
    core::Digest digest;
};
```

`OutputRecord` contains the logical path, output kind, content digest, size,
target, backend, and the stage key that produced it. `InputRecord` contains every
source, C header, manifest, lockfile, target descriptor, and explicit environment
input. Absolute paths are stored only in a local, non-reproducible debug log; the
canonical manifest uses build-root-relative logical paths.

`cora explain <artifact>` reads this manifest to answer which stage and inputs
produced an output. A manifest without a matching digest is rejected.

## Publish protocol

Publication is atomic per artifact and crash-safe for the output set:

1. Validate the `OutputPlan`: unique relative paths, no path traversal, no
   duplicate outputs, supported output kinds, target/backend agreement.
2. Verify every referenced artifact: content digest, manifest, and verifier
   record are current for this build.
3. Acquire output locks in canonical path order to avoid deadlocks.
4. Create missing output directories.
5. For each changed artifact, write bytes to a temporary file in the destination
   directory (same filesystem), apply permissions, flush, and `fsync`.
6. Atomically rename the temporary file over the destination. On Windows, use
   replace-existing semantics with a retry for transient sharing violations.
7. `fsync` the containing directory where the platform supports it.
8. Write `manifest/build.json` and its digest file last, so a manifest never
   describes an uncommitted output.
9. Update the action-cache output roots and release locks.
10. Emit `artifact.published` and `build.finished`.

If the process is interrupted:

- temp files are removed by the janitor;
- previously published outputs remain valid;
- the build manifest is either old or new, never partially written;
- a subsequent build compares output digests and resumes idempotently.

## No-op and incremental publishing

Publishing is content-addressed:

- if the destination already has the same content digest and mode, it is not
  rewritten;
- if only metadata changes, metadata is updated without rewriting bytes;
- changed outputs are replaced atomically, never truncated in place;
- removed outputs are deleted only when the output plan marks them as owned by
  the build and they are no longer produced;
- unrelated files in the output directory are never deleted unless the user
  explicitly requests `--clean`.

The publisher records ownership in `.cora-build/owned.json` and the build
journal so `cora clean` can remove only files the compiler created. A user file
with the same name is a diagnostic, not silent overwrite, unless `--force` is
explicit. `cora clean` never touches `.cora-cache`; `cora cache clean` never
touches the output tree.

## Multi-target publishing

For multiple targets and backends:

- each target/backend combination has a distinct output path;
- the same logical name in two targets never collides;
- executables receive the target's platform suffix (`.exe` on Windows);
- wasm outputs use `.wasm`; LLVM IR uses `.ll`; bitcode uses `.bc`; C uses `.c`;
- headers from different targets are separated when ABI-dependent;
- the build manifest lists every output with its target and backend;
- one target's publish failure does not delete another target's successful
  outputs, but the overall build exits non-zero.

The output plan is the single place where naming and collision rules live.

## Packaging and installation

`cora package` reads the same `OutputPlan` and build manifest. It does not
re-run compilation. The default archive is written to
`.cora-build/package/<name>-<version>.tar.zst`; `cora publish` uploads that
verified archive. Dependency resolution, fetching, and lockfile management are
package-manager concerns described in [`toolchain.md`](toolchain.md#package-manager),
not publishing stages.

Package archive rules:

- archive members are sorted by logical path;
- timestamps use `SOURCE_DATE_EPOCH` or a fixed constant;
- UID/GID/user names are normalized;
- executable bits are explicit and stable;
- symlinks are either preserved as relative links or rejected by policy; they
  are never followed outside the staging root;
- archive format and compression are explicit options and part of the package
  digest;
- a package manifest records the exact build manifest digest.

Install rules:

- the default installation prefix is
  `.cora-build/<target-triple>/<profile>/`, containing `bin/`, `lib/`, and
  `include/` (plus target-specific output components);
- `cora install --prefix PATH` selects a different prefix and copies or links
  from the verified output tree;
- install paths are computed from `install_component`, never from absolute
  source paths;
- shared-library search paths are relative or explicitly recorded;
- overwriting a different existing file requires `--force`;
- install is transactional per file and reports a summary.

## Permissions and security

- Output paths are normalized and checked to remain below the output root.
- A symlink in the output tree is not followed during publish; the publisher
  writes a regular file or an explicitly planned relative symlink.
- Executable mode is derived from the output kind and the target's platform
  rules, not from the host file's current mode.
- umask is applied explicitly and recorded in the publish policy when it can
  change output metadata.
- Artifact bytes are verified before any write. A digest mismatch is a
  quarantine event, not a partial publish.
- The publisher never invokes a shell for path operations and never concatenates
  user paths into a command string.

## Reproducibility

For identical inputs, flags, compiler version, and target, the output tree and
build manifest are byte-identical:

- no timestamps in files or manifest (except explicitly requested debug logs);
- no build directory or host path in canonical output;
- stable file ordering and permissions;
- stable line endings for generated source;
- build IDs are content-derived;
- environment variables that affect output are explicit inputs;
- output paths use `/` in the manifest regardless of host separator.

`cora build --reproduce` performs a clean build and an incremental build and
compares the output digests and manifest digests. It reports the first mismatch
with its output record, stage key, and producing artifact.

## Cache integration

Publishing is the last action-cache boundary:

```text
publish key = SHA-256(output plan digest, artifact digests, policy,
                      compiler version, target matrix)
```

The publish action record stores the output records and manifest digest in
`.cora-cache`. A cache hit for publishing still verifies that every destination
file in `.cora-build` matches the recorded digest and mode; if a user deleted or
modified an output, the publisher re-materializes it from CAS without
recompiling.

Published output paths are GC roots. Deleting `.cora-build` does not delete the
CAS entry; `cora cache gc` keeps artifacts referenced by a live build manifest
until the manifest is removed or expires. `cora clean` removes only the owned
build tree, and `cora cache clean` removes only the cache.

## Events

- `publish.started` -- output root and entry count.
- `publish.entry.written` -- logical path, kind, digest, size.
- `publish.entry.skipped` -- destination already matched.
- `publish.manifest.written` -- build manifest digest.
- `publish.completed` -- output count, bytes written, elapsed (not hashed).
- `publish.failed` -- first failing path and stable error code.
- `package.archive.started` / `package.archive.completed` /
  `package.archive.failed` -- reproducible archive creation.
- `package.publish.started` / `package.publish.completed` /
  `package.publish.failed` -- registry upload and verification.

## Diagnostics

| Code | Meaning |
| --- | --- |
| `err_output_path_escape` | Planned path resolves outside the output root |
| `err_output_duplicate` | Two entries claim the same path |
| `err_output_conflict` | Existing unowned file blocks a planned output |
| `err_output_write` | Temp write/rename/fsync failed |
| `err_output_verify` | Artifact digest/manifest mismatch before publish |
| `err_output_mode` | Permission/mode could not be applied |
| `err_package_archive` | Archive creation failed or was non-deterministic |
| `err_package_manifest` | Build manifest missing or inconsistent |

Every path diagnostic uses the logical output path and the absolute path only in
a local debug detail.

## Files

| File | Role | Status |
| --- | --- | --- |
| `include/cora/Publish/OutputPlan.h` | Output entries/plan/policy | Proposed |
| `include/cora/Publish/Publisher.h` | Publish orchestration | Proposed |
| `include/cora/Publish/BuildManifest.h` | Build manifest model | Proposed |
| `include/cora/Publish/Package.h` | Package/install planning | Proposed |
| `include/cora/Publish/OutputLock.h` | Per-path output locks | Proposed |
| `src/cora/Publish/Publisher.cpp` | Atomic publish implementation | Proposed |
| `src/cora/Publish/BuildManifest.cpp` | Canonical manifest encoding | Proposed |
| `src/cora/Publish/Package.cpp` | Archive/install implementation | Proposed |
| `tests/Cora/Publish/` | Atomicity/collision/reproducibility tests | Proposed |
