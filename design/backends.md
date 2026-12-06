# Code generation backends

> Status: **Partial**. The portable C backend (`cora::codegen::CBackend`) exists
> and consumes CIR + AIR. The LLVM, WebAssembly, and custom backend contracts,
> registry, and object emission are target design.

A backend turns a verified program into an object, source file, or module. Cora
ships four first-class backends:

| Backend | Input | Output | Primary use |
| --- | --- | --- | --- |
| **LLVM** | MIR (or AIR lowered to LLVM IR) | LLVM IR/bitcode, object, assembly | Native performance, wide target coverage |
| **WebAssembly** | MIR | `.wasm` module, relocatable `.o`, WAT | Sandboxed/browser/WASI targets |
| **C** | AIR (or MIR) | portable C11 source | Bootstrap, portability, inspection |
| **Custom** | MIR/AIR via stable ABI | object/module/source bytes | Research, vendor, and experimental targets |

Multiple backends can run for one build. A backend is never silently substituted
for another.

## Backend contract

```cpp
enum class BackendId : std::uint32_t { C, LLVM, Wasm, Custom, Invalid };
enum class BackendInputKind : std::uint8_t { CIR, AIR, MIR };
enum class BackendOutputKind : std::uint8_t {
    Object, Assembly, LLVMIR, LLVMBitcode, CSource, WasmModule, Wat,
    StaticLibrary, SharedLibrary, Executable, Metadata
};

struct BackendCapabilities {
    BackendId id;
    std::string name;
    std::string version;
    std::vector<BackendInputKind> inputs;
    std::vector<BackendOutputKind> outputs;
    std::vector<TargetTriple> targets;       // empty = query dynamically
    std::uint32_t features = 0;              // LTO, debug, coverage, PIC, ...
    bool deterministic = true;
    bool supports_incremental = true;
};

struct BackendInput {
    BuildUnitId unit;
    const TargetDescriptor &target;
    const Profile &profile;
    const cir::CIR *cir = nullptr;           // when capabilities allow
    const air::AIRModule *air = nullptr;
    const mir::MIRModule *mir = nullptr;
    const InterfaceManifest *interface = nullptr;
    const ContentAddressedStorage *cas = nullptr;
};

struct BackendOutput {
    BackendOutputKind kind;
    std::vector<std::uint8_t> bytes;
    std::vector<core::Digest> dependency_digests;
    std::vector<Diagnostic> diagnostics;
    std::vector<SymbolAddress> symbols;
    std::vector<RelocationInfo> relocations;
    bool succeeded = false;
};

class Backend {
public:
    virtual ~Backend() = default;
    virtual BackendCapabilities capabilities() const = 0;
    virtual BackendOutput emit(const BackendInput &input,
                               const BackendContext &context) = 0;
    virtual bool verify(const BackendOutput &output) const = 0;
};
```

Rules:

- A backend declares which input kinds it accepts. The driver lowers only as far
  as the selected backend requires.
- A backend declares its outputs before the build starts, so the planner can
  validate `--emit` and artifact kinds.
- A backend may not read source files, the environment, or the clock. Everything
  it needs is in `BackendInput` or explicitly passed in `BackendContext`.
- Test wrappers are ordinary exported C-ABI functions named by CIR. A backend
  must emit `cora_test_<id>` with the exact `uint32_t (*)(void)` signature and
  must not rename, inline away, or add hidden parameters. See
  [`testing.md`](testing.md).
- CIR data objects are emitted with target pointer width and endianness. A
  backend must not synthesize, reorder, or edit the `cora_test_table`
  descriptors; it only resolves their relocations.
- A backend that advertises `fuzz_coverage` lowers CIR block instrumentation to
  `cora_fuzz_cov_hit(guard_id)` with the stable guard id defined by CIR
  (module, function, and block index). A backend without that capability may
  still emit test and benchmark wrappers and run fuzz seed regression;
  `--require-coverage` rejects it for a campaign.
- A backend may not write directly to the final output path. It returns bytes;
  the publishing service verifies and atomically writes them.
- A backend failure is a unit failure. It does not crash the whole build unless
  the failure is an internal invariant violation.

## Backend registry

`BackendRegistry` resolves a backend by id, name, or path and validates
compatibility:

```cpp
struct BackendSelection {
    BackendId id;
    std::string name;
    std::filesystem::path plugin_path; // custom backend
    std::vector<TargetTriple> targets;
    std::uint32_t required_features = 0;
};
```

Selection precedence:

1. explicit `--backend` on the command line (may be repeated);
2. manifest `[[target]].backend` list;
3. the target descriptor's default backend order.

If more than one backend is selected for a target, each produces its own
artifact. If a requested backend cannot emit the requested artifact kind or does
not support the target, planning fails with `err_backend_unsupported`. There is
no fallback.

## LLVM backend

The LLVM backend translates verified MIR (or AIR, if the LLVM backend is the
first lowering consumer) to LLVM IR, then uses LLVM's target machine to produce
an object or assembly.

Pipeline:

1. Create an LLVM module for the codegen unit.
2. Declare target data layout and triple from `TargetDescriptor`.
3. Lower MIR functions, globals, symbols, relocations, and debug info.
4. Run LLVM's IR verifier.
5. Initialize the target, create a `TargetMachine` with the profile's
   optimization and codegen flags.
6. Emit object, assembly, LLVM IR, or bitcode as requested.
7. Verify the object format and architecture flags.
8. Return bytes plus symbol/relocation metadata.

Requirements and controls:

- LLVM version is part of the backend version and cache key.
- Target initialization must cover every architecture the toolchain advertises.
- Optimization level, size level, LTO mode, debug info, sanitizers, coverage,
  PGO, and target features are explicit inputs.
- The backend never uses the host triple unless the requested target is the
  host.
- Errors from LLVM are translated into Cora diagnostics with the offending
  function/symbol, not dumped as raw stderr.
- LLVM IR is emitted deterministically: stable symbol order, stable metadata
  numbering, no timestamps.

## WebAssembly backend

The Wasm backend targets `wasm32` (and experimentally `wasm64`) with or without
WASI. It can emit a final module or a relocatable object for `wasm-ld`.

Pipeline:

1. Validate the target descriptor: 32-bit pointers, wasm data layout, feature
   set (sign-ext, bulk-memory, reference-types, SIMD, threads, exceptions).
2. Lower MIR to wasm functions, globals, memory, data segments, tables, and
   imports/exports.
3. Classify the C ABI for wasm (parameters, returns, multi-value, sret/byval).
4. Lower indirect calls through the function table; emit table metadata.
5. Lower atomics/threads only when the target enables them; otherwise reject
   them with a capability diagnostic.
6. Emit a module with a deterministic section order, or a relocatable object
   with linking metadata.
7. Verify magic/version, section order, function/type indices, memory limits,
   and export/import names.

Limitations are explicit:

- C variadics require the target's varargs ABI support; unsupported calls are
  diagnosed, not silently miscompiled.
- Unwinding, TLS, and threads depend on the target feature set and runtime.
- `wasm32-unknown-unknown` has no filesystem or process model; the standard
  library exposes only the available subset.
- `wasm32-wasi` imports the WASI ABI declared by the selected sysroot.

Optional outputs: `.wasm`, `.wat`, and `.o`. WAT is for inspection and is never
linked.

## C backend

The C backend emits portable C11 source that preserves Cora semantics. It is the
bootstrap and portability backend and the easiest backend to audit.

Pipeline:

1. Use the verified AIR (or MIR, when the C backend is MIR-driven) and the
   target layout/ABI.
2. Emit type declarations with explicit fixed-width integer types, alignment
   attributes/`_Static_assert`, and `[[repr(C)]]` layout.
3. Emit functions with deterministic names, lowering Cora control flow to C
   control flow.
4. Lower references/borrows to pointers; lower bounds checks to explicit checks
   or `assert`-style traps.
5. Lower custom-width integers/floats to helper routines or masked operations.
6. Lower atomics to C11 atomics where the target supports them; otherwise emit
   target intrinsics or fail.
7. Emit `extern "C"` declarations and definitions with the requested linkage
   names.
8. Emit `#line` directives from source spans. The current driver preserves the
   source-manager path as the filename; configurable path remapping is not yet
   implemented.
9. Verify the generated C with an internal syntax check where feasible.

The C backend currently emits a subset for CIR + AIR (see
`src/Cora/CodeGen/CBackend.cpp`). It emits a self-contained C translation unit,
source `#line` mappings, and an optional companion header (`--emit-header`).
The header uses standard C declarations and wraps them in `extern "C"` for
C++ consumers. Source-level function identifiers are emitted without a Cora
name-mangling prefix so the C symbol remains the identifier's C ABI name. The
target design adds full type/layout coverage and ownership-safe lowering.

Generated C is an artifact, not a source of truth. It is cached by the backend
key and can be compiled by a conforming C compiler. The default build does not
require a host C compiler unless the C backend is selected and a final object or
executable is requested.

## Custom backends

Custom backends allow new architectures, research IRs, and vendor toolchains
without modifying the compiler core. Two forms are supported:

### In-process C++ plugin

A versioned C ABI:

```c
#define CORA_BACKEND_ABI_V1 1

typedef struct CoraBackendV1 {
    uint32_t abi_version;
    const char *name;
    const char *version;
    CoraBackendCapabilities (*capabilities)(void);
    CoraStatus (*emit)(const CoraBackendInput *, CoraBackendOutput *);
    void (*free_output)(CoraBackendOutput *);
    const char *(*last_error)(void);
} CoraBackendV1;

CoraBackendV1 *cora_backend_entry_v1(void);
```

The plugin ABI:

- passes a read-only canonical input buffer or a handle to the CAS;
- returns owned bytes, diagnostics, symbols, and relocations;
- never exposes C++ standard-library types across the boundary;
- is versioned and rejects an incompatible ABI before calling `emit`;
- documents thread-safety (one backend instance per thread or externally
  synchronized);
- may be loaded from a path or registered statically.

### Out-of-process backend

A JSON-RPC or length-prefixed protocol over stdin/stdout:

```text
initialize -> capabilities + ABI version
emit       -> output bytes + diagnostics + symbol/relocation metadata
shutdown
```

The driver launches the process in a temporary directory, passes inputs by file
or CAS path, enforces a timeout, and treats malformed output as a backend
failure. This form is suitable for backends written in other languages and for
sandboxing untrusted backends.

Custom backend cache keys include the plugin path (content digest, not absolute
path), plugin version, ABI version, and declared capabilities.

## Output verification

Every backend output is verified before publishing:

- object magic and architecture;
- section alignment and flags;
- symbol table validity and duplicate/undefined symbol policy;
- relocation kinds and addends;
- wasm magic/version/section order;
- C source is syntactically valid (best effort) and deterministic;
- output digest matches the bytes actually written.

A verification failure quarantines the cache entry and fails the unit.

## Cache

Backend cache key:

```text
input IR digest (MIR or AIR), backend id, backend version, plugin digest,
target descriptor digest, data layout, ABI, profile digest, backend flags,
debug/coverage/sanitizer options, dependency interface digests
```

Artifacts are stored under the `codegen` namespace. Symbol address metadata is
stored alongside the object so a relink can reuse symbols without re-emitting
code.

## Events

- `codegen.started` -- unit, backend, target, output kind.
- `codegen.progress` -- functions emitted.
- `codegen.completed` -- object digest, symbol count, relocation count.
- `codegen.failed` -- backend error category and first diagnostic.
- `codegen.verify.failed` -- output verification code.
- `backend.registered` / `backend.selected` -- registry events.

## Files

| File | Role | Status |
| --- | --- | --- |
| `include/cora/CodeGen/CBackend.h` | C backend API | Present |
| `src/cora/CodeGen/CBackend.cpp` | C backend implementation | Present |
| `include/cora/CodeGen/ObjectInput.h` | Object cache key input | Present |
| `include/cora/CodeGen/Backend.h` | Backend contract/capabilities | Proposed |
| `include/cora/CodeGen/BackendRegistry.h` | Backend selection/registry | Proposed |
| `include/cora/CodeGen/BackendInput.h` | Input bundle | Proposed |
| `include/cora/CodeGen/BackendOutput.h` | Output bundle | Proposed |
| `include/cora/CodeGen/LLVMBackend.h` | LLVM backend | Proposed |
| `include/cora/CodeGen/WasmBackend.h` | WebAssembly backend | Proposed |
| `include/cora/CodeGen/CustomBackend.h` | Plugin ABI | Proposed |
| `src/cora/CodeGen/LLVMBackend.cpp` | LLVM implementation | Proposed |
| `src/cora/CodeGen/WasmBackend.cpp` | Wasm implementation | Proposed |
| `src/cora/CodeGen/BackendRegistry.cpp` | Registry implementation | Proposed |
| `tests/Cora/CodeGen/CBackend.test.cpp` | C backend tests | Present |
| `tests/Cora/CodeGen/BackendContract.test.cpp` | Backend capability/output tests | Proposed |
