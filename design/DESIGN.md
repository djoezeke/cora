# Cora

Cora is a statically typed systems programming language. It is designed for
code that needs direct control over memory, layout, and hardware while keeping
the common case safe, readable, and fast to compile.

Cora is not a scripting language with systems features bolted on. The language
is built around a small set of primitives -- values, places, references, raw
pointers, explicit layout, and compile-time evaluation -- and every higher-level
feature is defined in terms of them.

## Design Principles

- **Predictable performance.** Language constructs have a defined cost. There
  is no hidden allocation, no implicit boxing, and no textual template
  expansion.
- **Explicit over implicit.** Layout, allocation, ownership transfer, ABI
  boundaries, and unsafe operations are visible in the source.
- **Safe by default, unsafe by opt-in.** Safe code cannot cause a use-after-free,
  a data race, or an out-of-bounds access. Operations the compiler cannot verify
  require an `unsafe` block or an `unsafe` function.
- **One toolchain.** The compiler, build driver, package manager, formatter,
  test runner, documentation generator, and debugger integration ship together
  and share one manifest format.
- **Fast by construction.** Compilation is incremental and content-addressed.
  Cached interfaces and cached addresses let unchanged units skip the frontend
  and the backend entirely.
- **Portable by design.** Target triples, explicit data models, and a
  freestanding subset make cross compilation a first-class workflow.

## Features

### Built-in C Interop

- C headers are imported directly from Cora source:

  ```cora
  import <stdio.h>;
  import <sys/socket.h>;
  ```

- No `bindgen`, no IDL, and no generated binding files. The compiler reads the
  C declarations and exposes them through the Cora type system.
- Interop is bidirectional. Cora functions and types can be exported to C with
  the C ABI:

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

- C variadics, function pointers, callbacks, and C-compatible unions are
  supported at the FFI boundary.

### Builtins and Standard Library

- Compiler-owned builtins live in `builtin/` and ship with the toolchain:
  prelude and intrinsic declarations, C ABI/libc shims, runtime/startup code,
  the `cora::build` API, and the built-in test and benchmark harnesses.
- The Cora-written standard library lives in `lib/`: `lib/core` is freestanding,
  and `lib/cora` provides hosted services. Both are versioned with the compiler.
- Builtins and the standard library are resolved from the toolchain sysroot
  before workspace, path, git, or registry packages. A project cannot shadow a
  builtin with a dependency of the same name.
- `#![no_std]` exposes the prelude and `core` but not hosted `cora` modules.
- Test and benchmark harnesses are builtins, so a project does not need an
  external test framework or benchmark dependency.

The directory contract is in [`structure.md`](structure.md#builtins).

### Visibility

- Everything is private by default.
- The `pub` modifier exposes an item to the enclosing module and, when
  re-exported, to other crates.
- Visibility is checked during name resolution, not at link time.

### Zero-Cost Generics

- Generic items are monomorphized for each concrete instantiation. There is no
  runtime dictionary, no boxing, and no implicit indirection.
- Generic parameters may be types, compile-time values, or parameter packs:

  ```cora
  func max<T>(a: T, b: T) -> T where T: Ordered {
      return if (a > b) { a } else { b };
  }

  struct FixedBuffer<T, usize N> {
      data: [T; N],
  }
  ```

- Bounds are expressed with `where` predicates and named constraints. Generic
  code is checked once, against its bounds, and instantiated without re-checking
  the body.
- Cora does not use C++-style textual template expansion or argument-dependent
  lookup (ADL).

### Function Overloading

- Functions may be overloaded by parameter types and arity.
- Overload resolution is deterministic and local. It considers the argument
  types, the expected return type, and the visible declarations in the current
  scope; it never searches unrelated namespaces.
- A call that is ambiguous is a compile-time error, not an arbitrary choice.

### Custom-Size Integers and Floats

- Integer and floating-point types may have non-standard widths:

  ```cora
  using i24 = int<24>;
  using u7 = uint<7>;
  using f16 = float<5, 10>;
  using f256 = float<19, 236>;
  ```

- Built-in aliases such as `i8`, `i32`, `u64`, `f32`, and `f64` are ordinary
  aliases over the same machinery.
- Literal suffixes name a type alias, so `0xFFFF_FFFF_u256` and `1.5f128` are
  range-checked at compile time.

### Custom Memory Layout

- Structure layout is explicit and stable when requested:

  ```cora
  [[repr(C)]]
  struct Header {
      magic: u32,
      length: u32,
  }

  [[packed]]
  struct WireHeader {
      tag: u8,
      value: u32,
  }
  ```

- `[[repr(C)]]`, `[[packed]]`, `[[align(N)]]`, and field-level alignment
  attributes control size, alignment, and field order.
- Unions have an explicit active field. Reading an inactive field is an unsafe
  operation with a documented validity requirement.
- There is no implicit vtable and no hidden base-class subobject.

### Cross Compilation

- Every build selects a target triple:

  ```text
  x86_64-unknown-linux-gnu
  aarch64-apple-darwin
  thumbv7em-none-eabi
  ```

- The target descriptor defines pointer width, endianness, data model, calling
  conventions, atomic support, and available operating-system facilities.
- The compiler does not require a host C toolchain to parse or check code. A
  linker or backend is needed only when producing a final artifact.

### Concurrency and Parallelism

- Threads, mutexes, channels, and thread pools are library facilities, not
  language keywords.
- The language provides atomic types, explicit memory orderings, and the rules
  that make data races undefined behavior in safe code.
- Safe shared access requires a synchronization primitive or an explicit
  atomic. Sending a raw pointer across a thread boundary requires an unsafe
  assertion by the programmer.
- The compiler may parallelize independent modules, functions, and generic
  instantiations, but diagnostics and cache writes remain deterministic.

### Extremely Fast Compilation

Cora is designed so that the common edit-compile-run loop does not repeat work:

- **Content-addressed cache.** Tokens, syntax trees, CIR interfaces, typed AIR,
  machine code, and final objects are keyed by a digest of their inputs. A hit
  is verified against a manifest before it is used.
- **Cached addresses.** The compiler records the address and interface
  fingerprint of every exported symbol. When a dependent unit is unchanged, the
  driver can reuse the cached object and its symbol addresses without
  re-running the frontend, the optimizer, or the backend.
- **Separate compilation.** A crate's public interface is a small, versioned
  artifact. Changing a function body does not invalidate dependents; changing
  its signature does.
- **No textual templates.** Generic instantiation is structural and
  deduplicated, so a header-like include model cannot cause exponential
  re-parsing.
- **Deterministic parallel builds.** Independent units compile in parallel and
  publish artifacts atomically. The resulting binary is reproducible for the
  same inputs and flags.

The pipeline is specified in [`pipeline.md`](pipeline.md).

### Unified Toolchain

A single `cora` driver provides:

- `cora build`, `cora check`, `cora run`, `cora test`, and `cora bench`;
- `cora fmt` and `cora doc`;
- `cora pkg init/add/remove/update/fetch/tree/build` for package workflows;
- `cora new`, `cora init`, `cora add`, `cora remove`, `cora update`,
  `cora fetch`, `cora vendor`, and `cora publish`;
- `cora package` and dependency resolution;
- target management and cross compilation;
- cache inspection and reproducible-build verification.

The default project format is a manifest plus source files. An external build
system is not required for the default path. A project that needs generated
sources or custom steps adds a deterministic `build.cora` script; it extends the
declarative manifest rather than replacing it.

Tests and benchmarks are first-class targets with built-in harnesses. Test
discovery is Go style and happens from the build-time AST: `test/`, `tests/`,
and `*_test.cora` modules contribute `test`, `bench`, and `fuzz` functions
without registration macros. Each entry is lowered to a target-independent CIR
wrapper with one C ABI, so the same test source works with every backend. A test
target uses the normal compiler pipeline and `test` profile; a benchmark target
uses the `bench` profile and a separate runner. The package manager resolves,
verifies, locks, and vendors dependencies but never compiles code. See
[`testing.md`](testing.md).

The cache root is `.cora-cache/` and the build root is `.cora-build/`. They are
separate generated directories with independent cleanup, sharing, and CI
semantics. The complete repository and project layout is defined in
[`structure.md`](structure.md).

## Cora as a Systems Language

Cora is intended for operating-system kernels, firmware, embedded controllers,
network stacks, databases, language runtimes, and performance-sensitive
services. The following sections define the parts of the language that make
that possible.

### Memory Model

Cora exposes a flat, byte-addressable memory model:

- A **value** is a typed datum. A **place** is a storage location that can hold
  a value.
- Memory is divided into **stack**, **static**, and **heap** storage. The
  language does not allocate on the heap implicitly.
- Every object has a **lifetime**. A reference may not outlive the object it
  refers to.
- Pointers carry **provenance**. Pointer arithmetic is permitted only within
  the allocation or object from which the pointer was derived.
- The memory model defines initialization, validity, aliasing, and access
  rules. Reading an uninitialized or invalid value is undefined behavior, even
  in unsafe code, unless the operation explicitly permits it.

### Ownership and Borrowing

- Every value has one **owner**. Assigning or passing an owning value moves it;
  the source binding becomes invalid until it is reinitialized.
- Types may opt into **copy semantics** when a bitwise copy is valid. Copying a
  type with a destructor is not implicit.
- A **shared borrow** (`&T`) grants read-only access. A **mutable borrow**
  (`&mut T`) grants exclusive access. A mutable borrow excludes all other
  borrows for its lifetime.
- Borrows are checked lexically and at call boundaries. The checker rejects
  use-after-move, dangling references, aliasing violations, and mutable access
  through a shared borrow.
- Lifetimes are inferred where possible and written explicitly at API
  boundaries where the relationship between inputs and outputs matters.
- Destructors run deterministically at the end of a scope, on early return, and
  during unwinding where unwinding is enabled.

### Unsafe Code

Safe Cora is memory-safe and data-race-free. Some operations cannot be verified
by the compiler; those operations require an explicit unsafe context:

```cora
unsafe func read_register(address: usize) -> u32 {
    let ptr := address as *const u32;
    return unsafe { *ptr };
}
```

- `unsafe { ... }` marks a block whose operations rely on programmer-provided
  invariants.
- `unsafe func` marks a function whose **caller** must uphold a documented
  contract. The body is not implicitly unchecked.
- Raw pointers (`*const T`, `*mut T`), pointer arithmetic, transmutation,
  volatile access, inline assembly, and unchecked integer operations are
  unsafe operations.
- Every unsafe API documents its **safety invariants**: what the caller must
  guarantee, what the callee guarantees, and what happens if the contract is
  violated.
- Unsafe code must still obey validity rules. It may not create a reference to
  an invalid value, read uninitialized memory as a typed value, or violate the
  aliasing model.

### ABI and FFI

Cora is ABI-aware at the source level:

- `extern "C"` selects the platform C calling convention.
- `[[repr(C)]]` gives a struct or union the C layout algorithm.
- `[[repr(transparent)]]` gives a single-field wrapper the layout of its field.
- `[[export_name("...")]]` and `[[no_mangle]]` control the emitted symbol.
- `extern "C" func` declarations may omit a body; the definition is provided by
  a C object or library.
- C variadics are declared with `...` and may only be called from unsafe code
  when the callee's contract requires it.
- Callbacks passed to C must use the C ABI and an FFI-safe signature.
- Unwinding across a C boundary is undefined unless the boundary uses
  `extern "C-unwind"`.

The layout and calling-convention rules are specified in the
[`SPECIFICATION.md`](../docs/SPECIFICATION.md), chapters 17 and 18.

### Freestanding and Hosted Environments

Cora distinguishes two environments:

- A **hosted** program has the standard library, an operating system, a
  process entry point, and a system allocator.
- A **freestanding** program has only the core language and whatever the
  program or its platform crate provides. It declares `#![no_std]` at the crate
  root and supplies its own entry point, panic handler, and allocator if needed.

Freestanding targets are first-class. A kernel or firmware image can use the
same compiler, the same generics, and the same layout attributes as a hosted
application, without linking a runtime it does not want.

### Concurrency

- Atomic loads, stores, read-modify-write operations, and fences expose the
  memory orderings defined by the platform model.
- Safe code may share immutable data freely and mutable data through a
  synchronization primitive. A data race is undefined behavior.
- The type system tracks whether a value may be transferred to another thread
  and whether it may be shared between threads. Types opt in or out explicitly.
- The language does not require a garbage collector, a global interpreter lock,
  or a built-in scheduler. Async executors and thread pools are libraries.

### Deterministic Resource Control

- Heap allocation is always explicit. A program that does not allocate has no
  allocator dependency.
- `defer` runs a statement when the enclosing scope exits, including on early
  return.
- Destructors and scope exits are ordered. Resource release does not depend on
  a tracing collector.
- Compile-time evaluation has a defined step budget, memory budget, and
  diagnostic behavior. A `comptime` function cannot loop forever or allocate
  without bound.
- The cache records every input that affects an artifact, so a build either
  reproduces the artifact or reports the input that changed.

### Compilation Model

The compiler is organized around explicit, verifiable boundaries:

```text
source -> tokens -> AST -> CIR -> typed AIR -> MIR -> object -> link
```

- **CIR** is the stable, serializable interface representation. It contains
  declarations, types, signatures, attributes, and provenance, but not function
  bodies unless the consumer needs them.
- **AIR** is the typed, target-independent representation used for safety and
  optimization passes.
- **MIR** is the target-lowered representation used for code generation.
- Every boundary has a verifier. A malformed artifact is rejected before it can
  affect a later stage.
- Interface artifacts are versioned by compiler version, language version,
  target features, and schema version. A mismatch is a cache miss, never a
  silent miscompile.

### Toolchain

The toolchain is designed to be usable without a second build system:

- The manifest declares packages, crates, targets, dependencies, profiles, and
  language editions.
- The driver computes the module graph, resolves dependencies, schedules
  compilation units, and publishes artifacts atomically.
- An optional `build.cora` script expresses generated sources, custom tools,
  and packaging as deterministic Cora code. It returns a plan and never writes
  outputs directly.
- The formatter is syntax-aware and preserves comments and attributes.
- The documentation generator reads the same interface artifacts as the
  compiler, so documentation cannot drift from the compiled API.
- The test runner, benchmark runner, and debugger integration share the same
  target and profile model.
- The package manager resolves one version per package, verifies checksums,
  records the graph in `cora.lock`, and supports registry, git, path, and vendor
  sources.
- Builds are reproducible by default: timestamps, random seeds, and absolute
  paths are excluded from artifacts or recorded as explicit inputs.
- Reusable artifacts live in `.cora-cache`; materialized outputs live in
  `.cora-build`. Either root can be deleted without corrupting the other.

## Goals

- Low-level memory access with explicit layout and provenance.
- Manual and predictable memory management.
- A minimal, optional runtime with no mandatory dependencies.
- Direct hardware and operating-system interaction.
- Static typing and compile-time checking.
- Unsafe operations that are explicit, auditable, and documented.
- Concurrency and atomic primitives with defined memory ordering.
- Portability through target triples and ABI/toolchain support.
- Deterministic resource control and reproducible builds.
- Good tooling and separate compilation.
- Built-in C interop with C and system ABIs.
- A built-in build system (`build.cora`), test runner, benchmark runner, and
  package manager.
- Compiler-owned builtins and standard library, separate from packages.

## Non-Goals

- No garbage collector and no cycle collector.
- No unsound use-after-free escape from safe code.
- No external build system in the default path.
- No mandatory runtime.
- No implicit heap allocation.
- No C++-style ADL or textual template expansion.
- No built-in async runtime, task scheduler, or network stack.
- No hidden reflection or runtime type inspection.
- No stable ABI for types that do not opt into one.

## Document Map

### Overview

- [`README.md`](README.md) -- design index, status legend, stage map, and
  maintenance rules.
- [`DESIGN.md`](DESIGN.md) -- this language overview.
- [`../docs/SPECIFICATION.md`](../docs/SPECIFICATION.md) -- the normative
  language specification.

### Pipeline and toolchain

- [`pipeline.md`](pipeline.md) -- canonical S00-S14 stage graph, the two
  principal IRs, cache boundaries, and parallel/multi-target execution.
- [`toolchain.md`](toolchain.md) -- driver, session, manifest, build planner,
  CLI, build scripts, testing, benchmarking, package management, output layout,
  and watch mode.
- [`testing.md`](testing.md) -- AST test discovery, the CIR test ABI, the
  harness, filters and tags, benchmarks, and fuzzing.
- [`structure.md`](structure.md) -- toolchain repository layout, Cora project
  layout, builtins, and `.cora-cache`/`.cora-build` ownership.
- [`source.md`](source.md) -- source snapshots, module identity, import
  resolution, C header units, and the module graph.

### Stage documents

- [`lexer.md`](lexer.md) -- S02 lexing: token model, scanning, error recovery,
  incremental lexing, and token artifacts.
- [`parser.md`](parser.md) -- S03 parsing: recovery strategy, AST construction,
  incremental parsing, and AST artifacts.
- [`ast.md`](ast.md) -- the structure-of-arrays syntax tree, node tags,
  declaration ranges, spans, invariants, and serialization.
- [`cir.md`](cir.md) -- S04 CIR: the stable, serializable, declaration-level IR,
  its instruction set, interface manifest, verifier, and declaration reuse.
- [`sema.md`](sema.md) -- S05 name resolution, type checking, layout, symbols,
  overloads, and public interface computation.
- [`comptime.md`](comptime.md) -- S06 deterministic compile-time evaluation,
  value model, fuel limits, and const artifacts.
- [`monomorphization.md`](monomorphization.md) -- S07 structural generic
  instantiation, instance identity, cross-crate bodies, and deduplication.
- [`borrow-checker.md`](borrow-checker.md) -- S09 ownership, moves, borrows,
  lifetimes, drops, `Send`/`Sync`, and unsafe contracts over typed AIR.
- [`air.md`](air.md) -- S08/S10 AIR: typed SSA, places, verifier, lowering, and
  the optimization pass pipeline.
- [`mir.md`](mir.md) -- S11 MIR: target lowering, ABI classification,
  legalization, register allocation, and object emission.
- [`backends.md`](backends.md) -- S12 LLVM, WebAssembly, C, and custom backend
  contracts, capabilities, output verification, and caching.
- [`linker.md`](linker.md) -- S13 link planning, linker drivers, object formats,
  symbol address caching, and reproducible linking.
- [`publish.md`](publish.md) -- S14 atomic output publication, build manifests,
  packaging, installation, and output verification.

### Cross-cutting services

- [`c-interop.md`](c-interop.md) -- built-in C header import, type mapping, ABI
  checking, macro constants, and exporting Cora with the C ABI.
- [`cache.md`](cache.md) -- content-addressed storage, action cache, stage keys,
  artifact manifests, negative caching, GC, and remote cache.
- [`events.md`](events.md) -- event bus, task graph, scheduler, worker pool,
  cancellation, and event replay.
- [`targets.md`](targets.md) -- target triples, descriptors, data models, ABIs,
  `cfg`, and multi-target builds.
- [`incremental.md`](incremental.md) -- query model, dependency graph, change
  classification, early cutoff, persistent build index, and reproducibility.
- [`diagnostics.md`](diagnostics.md) -- diagnostic model, stable codes,
  deterministic ordering, emitters, and configuration.

### Catalogs

- [`structs.md`](structs.md) -- exhaustive struct catalog with producers,
  consumers, and cache/wire/session classification.
- [`processes.md`](processes.md) -- exhaustive process catalog with triggers,
  inputs, outputs, parallelism, cache boundaries, events, and failure behavior.
- [`files.md`](files.md) -- source, header, tool, test, build, and design file
  map.

### Language references

- [`keywords.md`](keywords.md) -- strict and reserved keywords.
- [`attributes.md`](attributes.md) -- built-in attributes.
- [`cora.md`](cora.md) -- macros, functions, and syntax notes.
- [`cora.toml`](cora.toml) -- design manifest sample.
- [`grammer.cora`](grammer.cora) -- the worked syntax sample (working-tree
  modifications are not part of this design suite).
- [`grammer.ebnf`](grammer.ebnf) -- EBNF grammar placeholder; currently empty.
  The normative grammar remains the language specification and the worked
  sample until a synchronized EBNF is published.
