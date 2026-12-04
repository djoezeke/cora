# Targets, platforms, and architectures

> Status: **Proposed**. There is no target registry or target descriptor in the
> current tree. The target model is required for cross compilation, C interop,
> MIR lowering, and multi-target cache keys.

A target describes everything the compiler needs to know about the machine and
environment that will execute the program. Targets are data, not special cases
scattered through the compiler.

## Target triple

Cora uses the conventional target triple plus an optional ABI field:

```text
<arch>-<vendor>-<os>-<env>[-<abi>]
```

The triple is parsed into five fields (`arch`, `vendor`, `os`, `env`, `abi`).
Missing optional fields normalize to `unknown` (or `none` for a deliberately
absent OS), never to a host default.

Accepted examples, including registry shorthands:

```text
x86_64-unknown-linux-gnu
x86_64-pc-windows-msvc
aarch64-apple-darwin
aarch64-unknown-linux-musl
armv7-unknown-linux-gnueabihf
thumbv7em-none-eabi
riscv64gc-unknown-linux-gnu
wasm32-unknown-unknown
wasm32-wasi          -> wasm32-unknown-wasi-unknown
wasm32-wasip2        -> wasm32-unknown-wasip2-unknown
wasm64-unknown-unknown
```

Parsing rules:

- The canonical form is produced by the target registry and always has an
  explicit architecture and OS; vendor, environment, and ABI are `unknown`
  when not specified.
- Case is normalized to lower case.
- Aliases and shorthands are resolved through the registry, but the canonical
  form is what appears in cache keys and manifests.
- An ambiguous or unknown triple is an error with the closest known targets.

## Target descriptor

```cpp
struct TargetTriple {
    std::string arch;
    std::string vendor;
    std::string os;
    std::string env;
    std::string abi;
    std::string canonical() const;
    core::Digest digest() const;
};

enum class Endianness : std::uint8_t { Little, Big };
enum class DataModel : std::uint8_t { LP64, LLP64, ILP32, ILP32E, WASM32, WASM64 };
enum class ObjectFormat : std::uint8_t { ELF, MachO, COFF, Wasm, None };
enum class ExecutableFormat : std::uint8_t { ELF, MachO, PE, Wasm, Raw, None };
enum class UnwindModel : std::uint8_t { DWARF, SEH, Wasm, None };
enum class ThreadModel : std::uint8_t { POSIX, Windows, Wasm, None };

struct TargetDescriptor {
    TargetTriple triple;
    std::string name;
    Endianness endianness = Endianness::Little;
    DataModel data_model = DataModel::LP64;
    std::uint32_t pointer_bits = 64;
    std::uint32_t size_t_bits = 64;
    std::uint32_t char_bits = 8;
    std::uint32_t short_bits = 16;
    std::uint32_t int_bits = 32;
    std::uint32_t long_bits = 64;
    std::uint32_t long_long_bits = 64;
    std::uint32_t float_bits = 32;
    std::uint32_t double_bits = 64;
    std::uint32_t long_double_bits = 80;
    std::uint32_t stack_alignment = 16;
    std::uint32_t page_size = 4096;
    ObjectFormat object_format = ObjectFormat::ELF;
    ExecutableFormat executable_format = ExecutableFormat::ELF;
    UnwindModel unwind = UnwindModel::DWARF;
    ThreadModel threads = ThreadModel::POSIX;
    std::vector<std::string> cpu_features;
    std::vector<std::string> target_features;
    std::vector<std::string> cfg;
    std::string sysroot;
    std::vector<std::string> c_include_paths;
    std::vector<std::string> linker_paths;
    std::vector<std::string> default_backends;
    std::string default_linker;
    std::string dynamic_loader;
    std::string target_c_compiler; // only for the C backend's external step
    bool hosted = true;
    bool supports_atomics = true;
    bool supports_tls = true;
    bool supports_simd = true;
    bool supports_unwind = true;
    bool supports_shared_libraries = true;
    bool supports_pic = true;
    bool supports_pie = true;
    bool freestanding = false;
    core::Digest digest;
};
```

The descriptor is validated on load:

- pointer/`size_t`/`long` widths are consistent with the data model;
- endianness and object format are compatible with the architecture;
- stack alignment is a power of two and sufficient for the ABI;
- the default backends support the triple;
- the sysroot exists when a hosted target requires one;
- feature names are known and mutually compatible.

## Architectures

The registry ships descriptors for at least:

| Family | Architectures |
| --- | --- |
| x86 | `x86_64`, `i686` |
| ARM | `aarch64`, `armv7`, `armv7em`, `thumbv7em`, `thumbv6m` |
| RISC-V | `riscv32`, `riscv64`, `riscv64gc` |
| WebAssembly | `wasm32`, `wasm64` (experimental) |
| Other | `mips64`, `powerpc64le`, `s390x`, `avr` (where backends support them) |

An architecture entry supplies instruction-set features and the target-specific
lowering hooks. A target that a backend does not support is rejected at planning
time, not at link time.

## Data models and ABIs

| Data model | Pointer | `long` | Typical targets |
| --- | --- | --- | --- |
| LP64 | 64 | 64 | Linux/macOS 64-bit |
| LLP64 | 64 | 32 | Windows 64-bit |
| ILP32 | 32 | 32 | 32-bit Unix |
| ILP32E | 32 | 32 | Embedded ARM |
| WASM32 | 32 | 32 | wasm32 |
| WASM64 | 64 | 64 | wasm64 (experimental) |

C types such as `long`, `size_t`, `wchar_t`, and `intptr_t` map through the
descriptor, not through host `sizeof`. C interop and `[[repr(C)]]` layout use the
same data model, so a cross-compiled header import matches the target C ABI.

ABI details carried by the descriptor or a referenced ABI plugin:

- calling convention and parameter classification (SysV, AArch64 AAPCS, Win64,
  wasm C ABI, custom);
- aggregate passing/returning rules;
- variadic promotions;
- stack alignment and red zone;
- `char` signedness;
- bitfield allocation;
- symbol naming/mangling and leading underscore conventions;
- TLS model;
- unwind and exception tables;
- atomic lock-free width;
- dynamic loader and PLT/GOT model.

## Target registry

```cpp
class TargetRegistry final {
public:
    const TargetDescriptor *find(const TargetTriple &triple) const;
    std::vector<TargetDescriptor> list() const;
    Result<TargetDescriptor> loadFromFile(const std::filesystem::path &path);
    Result<TargetDescriptor> parseJson(std::string_view json);
};
```

Built-in targets live in `share/cora/targets/*.json` (or a compiled-in table for
bootstrap). Custom targets are JSON files with the same schema:

```json
{
  "schema": 1,
  "name": "my-riscv-board",
  "triple": "riscv32imac-unknown-none-elf",
  "data_model": "ILP32",
  "pointer_bits": 32,
  "endianness": "little",
  "object_format": "ELF",
  "executable_format": "ELF",
  "cpu_features": ["m", "a", "c"],
  "default_backends": ["llvm"],
  "linker": "riscv64-unknown-elf-ld",
  "freestanding": true
}
```

A target file is content-hashed. Its digest is part of every target-dependent
cache key, so editing a custom target invalidates only the units that depend on
it.

## `cfg` model

`cfg` predicates are evaluated from a canonical, explicit context:

```text
target_arch, target_vendor, target_os, target_env, target_abi, target_family,
target_pointer_width, target_endian, target_has_atomic, target_has_tls,
target_feature, target_os_version, panic, debug_assertions,
feature = "...", package = "...", test, proc_macro
```

Environment variables are not a `cfg` source unless the manifest explicitly
declares them. Any declared environment value is recorded in the build manifest
and cache key. This prevents an unnoticed host environment from changing a
cross build.

## Multi-target builds

A build matrix is:

```text
packages x units x targets x profiles x backends
```

Planning rules:

- Each target has its own output directory and cache namespace.
- Target-independent stages (tokens, AST) are shared across targets only when
  their inputs and `TargetScope` match.
- CIR is shared when `cfg` expansion is identical.
- Sema, AIR safety, and optimization are shared when the data model and ABI
  digest are identical.
- MIR, codegen, and link are per target.
- A build can request multiple backends for one target; each output is distinct.

Cross-compilation requirements:

- The frontend never invokes the host C compiler or assumes host layouts.
- The C importer uses the target sysroot and target predefined macros.
- The LLVM backend requires LLVM target support for the triple.
- The Wasm backend requires a compatible `wasm-ld`/runtime for linking.
- The C backend may require a target C compiler and linker; that requirement is
  declared in the manifest and checked at planning time.
- A hosted target without a sysroot fails with a clear diagnostic unless the
  user requests a freestanding build.

## Cache identity

`TargetDescriptor::digest` includes every field that can affect code generation,
layout, ABI, C interop, or linker behavior. It excludes display names, absolute
paths, and mutable metadata. The digest is included in cache keys at every
target-dependent stage.

A target descriptor change is a first-class cache invalidation event:
`target.changed` marks all units whose `TargetScope` is `data-model` or `abi`
dirty.

## Events

- `target.registered` -- target id and digest.
- `target.selected` -- target for a build unit.
- `target.changed` -- descriptor digest changed.
- `target.unsupported` -- no backend/linker supports the requested target.

## Files

| File | Role | Status |
| --- | --- | --- |
| `include/cora/Target/TargetTriple.h` | Triple parsing/canonicalization | Proposed |
| `include/cora/Target/TargetDescriptor.h` | Descriptor and enums | Proposed |
| `include/cora/Target/TargetRegistry.h` | Built-in/custom targets | Proposed |
| `include/cora/Target/DataLayout.h` | Size/alignment/ABI helpers | Proposed |
| `include/cora/Target/Cfg.h` | `cfg` context and predicates | Proposed |
| `src/cora/Target/TargetTriple.cpp` | Triple implementation | Proposed |
| `src/cora/Target/TargetRegistry.cpp` | Registry and JSON loader | Proposed |
| `src/cora/Target/DataLayout.cpp` | Layout helpers | Proposed |
| `share/cora/targets/*.json` | Built-in target descriptors | Proposed |
| `tests/Cora/Target/` | Triple/descriptor/cfg tests | Proposed |
