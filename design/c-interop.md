# Built-in C interoperability

> Status: **Proposed**. The language design and C backend contain the ABI
> vocabulary (`extern "C"`, `[[repr(C)]]`, `[[no_mangle]]`, `[[export_name]]`),
> but header import, C parsing, type mapping, and ABI verification are not yet
> implemented.

Cora imports C headers directly:

```cora
import <stdio.h>;
import <sys/socket.h>;
import c "vendor/api.h";
```

There is no bindgen step, no IDL, and no generated binding file in the default
path. The compiler locates the header, preprocesses it, parses C declarations,
maps them into CIR, and exposes them through the Cora type system. The reverse
direction exports Cora declarations with the C ABI.

## Goals

- Read the common C11 language plus documented GNU/Clang extensions.
- Preserve layout, alignment, calling convention, symbol names, and linkage.
- Diagnose unsupported constructs at the header location; never silently
  generate a wrong ABI.
- Cache the preprocessed header closure and imported declarations.
- Support cross compilation with the target's include paths and predefined
  macros.
- Make unsafe C operations explicit in Cora's safety model.

## Import pipeline

```text
import <header.h>
   |
   v
CImportResolver      locate header + include closure, target sysroot
   |
   v
CPreprocessor        macros, conditionals, include guards, pragmas
   |
   v
CParser              C translation unit / declarations / types / expressions
   |
   v
CTypeMapper          C types -> Cora CIR types + target layout
   |
   v
CAbiChecker          struct layout, calling convention, variadics, callbacks
   |
   v
CImportUnit          synthetic module of extern "C" declarations + consts
   |
   v
CIR / sema           imported declarations join the normal name/type pipeline
```

The imported unit is a normal `ModuleNode` of kind `CHeader` in the module graph.
A Cora module that imports it depends on its interface digest, not on the header
text at every use site.

## Header resolution

Search order:

1. manifest `[interop.c].include` paths, in declared order;
2. command-line `-I` paths;
3. the target sysroot's include and target include directories;
4. built-in toolchain headers for the selected target.

`#include <...>` searches system paths; `#include "..."` searches the including
file's directory first, then the system paths. The resolver records every
candidate and the reason it was accepted/rejected. The resolved header closure
is part of the cache key.

Predefined macros are target-derived, not host-derived:

```text
__cora__          1
__STDC_VERSION__  configured C standard
target/OS/arch macros from TargetDescriptor
size/endian/alignment macros where required by the header
```

Host predefined macros never leak into a cross build. User `-D`/`-U` flags are
canonicalized and sorted in the cache key.

## C preprocessor

The built-in preprocessor supports:

- object-like and function-like macros, variadic macros, token pasting, string
  literalization;
- conditional inclusion (`#if`, `#ifdef`, `#ifndef`, `#elif`, `#else`, `#endif`);
- `defined`, integer constant expressions, `__has_include`, `__has_feature` for
  documented features;
- include guards, `#pragma once`, include depth limits, and include cycles
  (allowed but guarded);
- `#line` mapping for diagnostics;
- target-defined macros and manifest/CLI defines.

Unsupported constructs are diagnosed, not approximated. Examples: `#include`
of a generated file not present in the target sysroot, `_Pragma` with an unknown
effect, `#embed` if not enabled by the selected C standard, or an unexpanded
assembler macro in a declaration.

The preprocessed output is stored as a token stream plus a source map back to the
original header files. Diagnostics point at the original header and the macro
expansion chain.

## C parser

The C parser produces a minimal C translation unit:

```cpp
struct CTranslationUnit {
    std::vector<CDecl> declarations;
    std::vector<CInclude> includes;
    std::vector<CPragma> pragmas;
    std::vector<CDiagnostic> diagnostics;
    core::Digest token_digest;
};

struct CDecl {
    CDeclKind kind;              // function, variable, typedef, struct, union, enum
    std::string name;
    CType type;
    CStorageClass storage;
    std::vector<CAttribute> attributes;
    core::SourceSpan span;
};

struct CType {
    CTypeKind kind;              // builtin, pointer, array, function, record, enum
    std::string name;
    std::uint64_t array_length = 0;
    std::vector<CType> params;
    CType *pointee = nullptr;
    bool is_const = false;
    bool is_volatile = false;
    bool is_restrict = false;
    bool is_variadic = false;
};
```

Supported C surface:

- declarations, typedefs, tags, forward declarations;
- pointers, arrays (including incomplete arrays), function pointers, callbacks;
- structs, unions, bitfields, anonymous members, flexible array members;
- enums with explicit values;
- `const`/`volatile`/`restrict` qualifiers;
- storage classes and `extern` linkage;
- `_Atomic`, `_Alignas`, `_Alignof`, `_Static_assert`, `_Noreturn`,
  `_Thread_local`;
- C11 `_Generic` where it can be resolved at import time;
- documented GNU extensions: `__attribute__`, `__extension__`, statement
  expressions only when statically evaluable, `typeof`, `__builtin_*` whitelist.

Constructs that cannot be represented safely become explicit unsupported
diagnostics or opaque declarations with a documented ABI. They never become a
silently guessed type.

## Type mapping

| C type | Cora type | Notes |
| --- | --- | --- |
| `void` | `void` | Return type only; `void*` maps to raw pointer |
| `_Bool` | `bool` | C ABI representation may be 1 byte |
| `char` | target `c_char` | Signedness is target-dependent |
| `signed char` / `unsigned char` | `i8` / `u8` | C ABI |
| `short` / `unsigned short` | `c_short` / `c_ushort` | Target width |
| `int` / `unsigned int` | `c_int` / `c_uint` | Target width |
| `long` / `unsigned long` | `c_long` / `c_ulong` | LP64 vs LLP64 |
| `long long` | `c_longlong` / `c_ulonglong` | At least 64-bit |
| `float` / `double` | `f32` / `f64` | C ABI |
| `long double` | `c_longdouble` | Target-specific; may be unsupported |
| `size_t` / `ptrdiff_t` | `usize` / `isize` | Target data model |
| `intptr_t` / `uintptr_t` | `isize` / `usize` | Target data model |
| `wchar_t` | `c_wchar` | Width/signedness target-dependent |
| `T*` | `*mut T` / `*const T` | Qualifiers and provenance |
| `T[N]` | `[T; N]` or pointer in parameter position | C array decay |
| `struct S` | `[[repr(C)]] struct S` | Field order/layout preserved |
| `union U` | `[[repr(C)]] union U` | Active-field access is unsafe |
| `enum E` | `[[repr(C)]] enum E` | Underlying type from C ABI |
| `T (*)(A...)` | `extern "C" func(A...) -> T` | Function pointer |
| `va_list` | target `c_va_list` | Variadic ABI type |
| `_Atomic T` | target atomic type | Memory order at call site |

C `restrict` has no Cora type-level equivalent; it is recorded as an ABI
attribute and imposes a caller contract. C `volatile` maps to an explicit
volatile type/operation. C bitfields map to a packed record with documented
accessor semantics; taking their address is an error.

## ABI and layout

`CAbiChecker` verifies:

- struct/union size, alignment, and field offsets against the target C ABI;
- bitfield allocation unit, endianness, and packing;
- enum underlying type and value range;
- calling convention, parameter classification, return classification, and
  hidden sret/this parameters;
- variadic promotions (`float` -> `double`, small integers -> `int`);
- function pointer ABI, including callbacks and `noreturn`;
- TLS model for `_Thread_local`;
- `_Atomic` size/alignment and lock-free properties where observable;
- `_Alignas` and packing attributes;
- symbol name, visibility, and linkage.

A layout mismatch is a compile-time error. The compiler may emit a
`_Static_assert` in generated C to catch a mismatch with the real C compiler at
C-backend build time, but the Cora-side check remains authoritative for the
selected target descriptor.

## Functions, variadics, callbacks

- Imported functions become `extern "C"` declarations. Calling one is safe only
  if the header/import marks a verified contract; otherwise it is unsafe.
- Variadic functions use the target C ABI. Cora supports declaring and calling
  them from unsafe code; the call site must supply promoted argument types.
- Function pointers and callbacks require the C ABI. A Cora function passed to C
  must be `extern "C"` and FFI-safe.
- Unwinding across a C boundary is undefined unless the declaration uses
  `extern "C-unwind"` and the target/runtime supports it.
- C functions that return pointers carry no lifetime; the importer exposes raw
  pointers and requires the caller to supply an unsafe validity contract.
- `[[link_name("...")]]` maps a Cora name to the exact C symbol. `[[no_mangle]]`
  preserves the source name; otherwise the backend uses the target's C mangling
  rules.

## Macros and constants

Object-like macros that expand to a constant expression are evaluated and
exposed as `comptime` constants when their type can be inferred:

```c
#define BUFSIZ 8192
#define VERSION "1.2.3"
```

Function-like macros are imported only when the importer can prove a typed,
side-effect-free expansion. Otherwise the macro is unavailable and a diagnostic
names it. This prevents a macro with hidden control flow or token-pasting from
silently changing semantics.

`#include` guards, feature macros, and target macros are resolved during
preprocessing and are not exposed as Cora declarations.

## Exporting Cora to C

```cora
[[repr(C)]]
pub struct Point {
    x: i32,
    y: i32,
}

[[no_mangle]]
pub extern "C" func cora_point_len(p: Point) -> i32 {
    return p.x + p.y;
}
```

Rules:

- `extern "C"` selects the target C ABI.
- `[[repr(C)]]` gives a struct/union the C layout algorithm.
- `[[repr(transparent)]]` gives a wrapper the layout of its field.
- `[[export_name("...")]]` / `[[link_name("...")]]` control the symbol.
- `[[no_mangle]]` suppresses Cora mangling.
- Exported types must be FFI-safe: fixed layout, no unchecked references to
  non-C types, no generics without explicit instantiation, no unwinding across
  the boundary unless declared.
- The C header generator (optional `cora doc --c-header`) reads the same
  interface manifest as the compiler, so the exported header cannot drift from
  the compiled ABI.

## Safety at the boundary

- A C pointer has no Cora lifetime. Creating a reference from a raw pointer is
  unsafe and must document validity, alignment, aliasing, and lifetime.
- A C function pointer called from Cora is unsafe unless the import carries a
  verified contract.
- A callback invoked by C must not unwind unless the ABI explicitly supports it.
- A C `union` read of an inactive field is unsafe and requires a validity proof.
- C global mutable state is not `Sync` by default. Sharing it across threads
  requires an unsafe assertion or a synchronization primitive.
- The borrow checker treats an FFI call as an opaque side effect: it may read or
  write any pointer argument, so live loans through those pointers must be
  respected.

## Cache and dependency tracking

`CHeaderInput` includes:

```text
header logical path, preprocessed token digest, include closure digests,
include path list, define/undef set, target sysroot digest, target triple,
C standard, importer version, builtin parser mode, feature macros
```

Artifacts:

- `CHeaderArtifact` -- preprocessed token stream + source map + diagnostics;
- `CImportArtifact` -- CIR declarations + interface entries + layout/ABI digest;
- `CDepInfo` -- all headers read, for incremental invalidation.

Changing any included header invalidates only the C import unit and its
dependents. A C header cache hit can skip preprocessing and parsing entirely.

## Diagnostics

Representative codes:

| Code | Meaning |
| --- | --- |
| `err_c_header_not_found` | Header not found; lists search paths |
| `err_c_include_cycle` | Unguarded include cycle |
| `err_c_macro_unsupported` | Macro cannot be represented |
| `err_c_type_unsupported` | C type has no safe Cora mapping |
| `err_c_layout_mismatch` | C layout/ABI check failed |
| `err_c_abi_unsupported` | Calling convention or variadic ABI unsupported |
| `err_c_unwind_boundary` | Unwind across a non-unwind ABI |
| `err_c_unsafe_call` | Unsafe C function called without unsafe context |
| `err_c_static_assert` | Imported `_Static_assert` failed |

Every diagnostic points at the original header span and includes the macro
expansion chain when applicable.

## Events

- `cimport.started` -- header, target, include closure.
- `cimport.preprocessed` -- token count, macro count.
- `cimport.parsed` -- declaration count, unsupported count.
- `cimport.mapped` -- CIR declaration count, layout digest.
- `cimport.completed` -- interface digest.
- `cimport.failed` -- first diagnostic.

## Files

| File | Role | Status |
| --- | --- | --- |
| `include/cora/Interop/CHeaderImporter.h` | Import orchestration | Proposed |
| `include/cora/Interop/CPreprocessor.h` | Built-in preprocessor | Proposed |
| `include/cora/Interop/CParser.h` | C declaration parser | Proposed |
| `include/cora/Interop/CTypes.h` | C type/declaration model | Proposed |
| `include/cora/Interop/CTypeMapper.h` | C-to-Cora type/layout mapping | Proposed |
| `include/cora/Interop/CAbiChecker.h` | ABI/layout verification | Proposed |
| `include/cora/Interop/CHeaderArtifact.h` | Cacheable header artifact | Proposed |
| `include/cora/Interop/CDepInfo.h` | Header dependency tracking | Proposed |
| `src/cora/Interop/CHeaderImporter.cpp` | Import implementation | Proposed |
| `src/cora/Interop/CPreprocessor.cpp` | Preprocessor implementation | Proposed |
| `src/cora/Interop/CParser.cpp` | Parser implementation | Proposed |
| `src/cora/Interop/CTypeMapper.cpp` | Mapping implementation | Proposed |
| `src/cora/Interop/CAbiChecker.cpp` | ABI checks | Proposed |
| `tests/Cora/Interop/` | Header/ABI/type-mapping tests | Proposed |
