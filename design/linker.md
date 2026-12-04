# Assembly and linking

> Status: **Proposed**. The current C backend can emit C source; there is no
> built-in object writer, linker driver, or symbol-address cache in the tree.

Linking is the last executable-producing stage. It combines backend outputs,
runtime support, C libraries, and startup objects into an executable, static
library, shared library, or WebAssembly module. The link plan is content-keyed
and reproducible.

## Contract

```text
BackendOutput objects/sources + libraries + runtime + target + profile
        |
        v
LinkPlanner -> LinkPlan
        |
        v
LinkerDriver (system linker, bundled lld, wasm-ld, custom)
        |
        +--> executable / static library / shared library / wasm module
        +--> map file, symbol table, diagnostics
        |
        v
LinkArtifact + SymbolAddressManifest
```

The linker is not a compiler stage that reads source. It receives object/module
inputs and a complete, ordered link plan. If an object is missing, the planner
reports the unit that failed to produce it rather than invoking the linker with
a partial set.

## Link plan

```cpp
enum class LinkOutputKind : std::uint8_t {
    Executable, StaticLibrary, SharedLibrary, WasmModule, RelocatableObject
};

struct LinkInput {
    ArtifactId artifact;
    LinkInputKind kind;       // Object, StaticArchive, SharedLibrary, WasmObject,
                              // StartupObject, Runtime, CSourceCompiled, Script
    std::string logicalName;  // path remapped for determinism
    core::Digest digest;
    std::uint32_t group = 0;  // link group / --start-group equivalent
    std::uint32_t order = 0;  // canonical order within the group
    bool whole_archive = false;
    bool as_needed = true;
};

struct LinkPlan {
    LinkUnitId unit;
    LinkOutputKind kind;
    TargetDescriptor target;
    std::vector<LinkInput> inputs;
    std::vector<std::string> libraries;      // -l names, relative to sysroot
    std::vector<std::filesystem::path> libraryPaths;
    std::filesystem::path sysroot;
    std::string entrySymbol;
    std::string soname;
    std::string outputName;
    LinkOptions options;                     // PIE, relro, strip, build-id, ...
    std::vector<std::string> linkerArgs;     // canonical extra args
};
```

Plan construction:

1. Collect the object/module artifact for every codegen unit in the link unit.
2. Add runtime startup objects and compiler-rt/libgcc equivalents selected by
   the target and profile.
3. Add static archives in dependency order; duplicate symbols are resolved by
   link order and the explicit group markers.
4. Add shared libraries with `as-needed` semantics where supported.
5. Add C libraries and system libraries declared by the manifest and C imports.
6. Resolve the entry point (`main`, `_start`, `_initialize`, or a target-specific
   entry) from the profile and crate type.
7. Validate that the target, object format, architecture, and ABI of every input
   match the link unit.
8. Canonicalize the plan: stable input order, relative/logical paths, sorted
   flags.
9. Compute the link key before invoking the linker.

## Linker drivers

```cpp
class LinkerDriver {
public:
    virtual LinkerCapabilities capabilities() const = 0;
    virtual LinkResult link(const LinkPlan &plan,
                            const LinkContext &context) = 0;
};
```

| Driver | Use |
| --- | --- |
| `SystemLinker` | Invoke the target's system linker (`ld`, `ld.lld`, `link.exe`). |
| `LldLinker` | Bundled LLVM `lld` for deterministic cross-linking. |
| `WasmLinker` | `wasm-ld` for relocatable wasm objects. |
| `ArchiveWriter` | Built-in deterministic static archive writer. |
| `CustomLinker` | Explicit path/plugin declared in the manifest. |

Selection is explicit per target: manifest, target default, or command line. The
driver records the linker identity, version, and arguments in the cache key and
the build manifest.

## Object formats

| Target family | Object | Executable/shared | Archive |
| --- | --- | --- | --- |
| ELF (Linux/BSD) | ELF relocatable | ELF executable / `.so` | `ar`/thin archive |
| Mach-O (macOS/iOS) | Mach-O object | Mach-O executable / `.dylib` | `libtool`/static archive |
| COFF (Windows) | COFF object | PE/COFF `.exe` / `.dll` | `.lib` archive |
| WebAssembly | wasm relocatable object | `.wasm` module | wasm archive |

The object writer/backend is responsible for format correctness. The linker
planner rejects a mixed-format input set before invoking the linker.

## Reproducibility

Link output must be reproducible for identical inputs and flags:

- input order is canonical; archives are built with sorted members and normalized
  timestamps/UID/GID;
- absolute paths are remapped to logical paths or build-root-relative paths;
- `SOURCE_DATE_EPOCH` is honored for embedded timestamps;
- build IDs are content-derived, not random;
- linker map files use logical paths;
- temporary files use deterministic names within the build directory;
- host locale and timezone do not affect output;
- `--build-id=sha1|sha256|none` is an explicit cache key input.

`cora build --reproduce` rebuilds from clean and compares hashes; a mismatch
reports the first differing artifact and its key.

## Symbol address cache

Re-linking after a body-only change can reuse objects and symbol addresses:

```cpp
struct SymbolAddress {
    std::string name;
    std::uint64_t value = 0;
    std::uint64_t size = 0;
    std::uint32_t section = 0;
    std::uint8_t binding = 0;   // local, global, weak, hidden
    std::uint8_t visibility = 0;
    core::Digest object;
};

struct SymbolAddressManifest {
    core::Digest objectDigest;
    TargetTriple target;
    std::vector<SymbolAddress> symbols;
    core::Digest digest;
};
```

Rules:

- A symbol address is reusable only when its object digest, target, ABI, and
  section layout are unchanged.
- An interface change that alters a symbol's size, binding, or section
  invalidates the manifest for that object.
- The linker may still relocate addresses; cached addresses are hints for
  incremental link planning and diagnostics, never a substitute for the actual
  link.

## Diagnostics

Link failures report:

- the logical link unit and output kind;
- missing/duplicate symbol names and the objects that reference/define them;
- incompatible architecture, object format, or ABI inputs;
- library not found, with the search paths tried;
- linker command and exit code (paths remapped for reproducibility);
- relocation overflow or section overflow with the offending section/symbol.

The driver never prints a raw linker command line containing absolute host paths
in a reproducible build. It prints the logical form and stores the full command
in a local debug log when requested.

## Cache

Link cache key:

```text
link plan canonical digest, object/archive/library digests, target descriptor,
linker identity + version, link options, entry/soname, profile,
runtime/startup digests, build-id policy
```

`LinkArtifact` stores the output bytes, symbol table, map file (optional),
diagnostics, and a `SymbolAddressManifest`. A failed link publishes a negative
artifact only when the failure is deterministic and reusing it is safe.

## Events

- `link.planned` -- input count, output kind, target.
- `link.started` -- linker identity/version.
- `link.completed` -- output digest, symbol count, size.
- `link.failed` -- missing symbol / incompatible input / linker error.
- `link.symbols.updated` -- symbol address manifest digest.
- `link.cache.hit` -- a complete link was restored.

## Parallelism

- Multiple link units (different targets, binaries, libraries, tests) link in
  parallel.
- Within one link unit, the linker is a single external process; object
  compilation is the parallel part.
- Archive writing can be parallel across archives but deterministic within each.
- A link task is never started until every input artifact is verified and
  published.

## Files

| File | Role | Status |
| --- | --- | --- |
| `include/cora/Linker/LinkPlan.h` | Link plan/input/options | Proposed |
| `include/cora/Linker/LinkerDriver.h` | Linker driver contract | Proposed |
| `include/cora/Linker/SystemLinker.h` | System linker adapter | Proposed |
| `include/cora/Linker/LldLinker.h` | Bundled lld adapter | Proposed |
| `include/cora/Linker/WasmLinker.h` | wasm-ld adapter | Proposed |
| `include/cora/Linker/ArchiveWriter.h` | Deterministic archive writer | Proposed |
| `include/cora/Linker/SymbolAddress.h` | Symbol address manifest | Proposed |
| `include/cora/Linker/LinkArtifact.h` | Cacheable link result | Proposed |
| `src/cora/Linker/LinkPlanner.cpp` | Plan construction | Proposed |
| `src/cora/Linker/SystemLinker.cpp` | Process invocation | Proposed |
| `src/cora/Linker/WasmLinker.cpp` | Wasm linking | Proposed |
| `tests/Cora/Linker/` | Link plan/archive/reproducibility tests | Proposed |
