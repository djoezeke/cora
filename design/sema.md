# Semantic analysis: names, types, and layout

> Status: **Partial**. `Sema`, `NameResolver`, `TypeChecker`, `Types`,
> `SymbolTable`, `ComptimeEvaluator`, `Monomorphizer`, and `PassManager` exist
> with a working subset: primitive and composite types, symbols, basic
> generics, and integer comptime evaluation. Traits, full pattern checking,
> target layouts, and interface digests are target design.

Semantic analysis turns untyped CIR into a typed, target-aware semantic unit.
It resolves names, checks types, computes layouts, evaluates compile-time
queries, discovers generic instances, and produces the public interface that
dependent modules consume.

It does **not** perform ownership and borrow checking. That is a separate stage
over typed AIR, described in [`borrow-checker.md`](borrow-checker.md).

## Contract

```text
CIR + imported InterfaceManifests + TargetDescriptor
        |
        v
Sema pipeline
  NameResolver
  TypeChecker
  LayoutEngine
  ComptimeEvaluator
  Monomorphizer / instance discovery
  InterfaceBuilder
        |
        +--> SemanticUnit (typed declarations, type table, layouts)
        +--> InterfaceManifest (public surface + digest)
        +--> generic instance worklist
        +--> diagnostics
        |
        v
AIR lowering (per function/instance)
```

The semantic unit is target-specific when layout, ABI, or `cfg` is involved. The
cache key includes the target data model and ABI digest, not just the triple
string.

## Components

| Component | Responsibility |
| --- | --- |
| `NameResolver` | Scopes, imports, visibility, `use`/alias binding, symbol creation |
| `TypeChecker` | Expression/statement typing, coercions, overload resolution, constraints |
| `Types` | Interning and canonicalization of semantic types |
| `SymbolTable` | Lexical and module scopes; stable symbol identity |
| `LayoutEngine` | Size, alignment, offsets, enum representation, ABI layout |
| `ComptimeEvaluator` | Constant expressions, array lengths, const generics, `cfg` |
| `Monomorphizer` | Generic instance discovery, specialization, deduplication |
| `InterfaceBuilder` | Public surface extraction and digest computation |
| `PassManager` | Ordered semantic passes over a module |
| `Sema` | Orchestrates the pipeline and owns the typed result |

## Name resolution

Resolution is lexical, deterministic, and independent of declaration order
within a module.

Scopes, from inner to outer:

1. block/local scope;
2. function parameters and generic parameters;
3. item scope of the module;
4. imported names and prelude;
5. package root and extern/prelude modules.

Rules:

- Every `Symbol` has a `SymbolId` derived from its canonical path and
  declaration kind. IDs are stable across compilations, not pointers or vector
  indices.
- Duplicate declarations in the same scope are errors unless they are valid
  overloads.
- `pub` controls visibility. A private item is visible only within its module
  and its descendants, never at link time.
- Imports are resolved before item bodies. A module's public names are built
  from its declarations plus explicit re-exports, never from transitive imports.
- Generic parameters shadow outer names but not item names.
- `use` aliases are resolved at the import site, not at every use.
- The prelude is explicit and target-aware (`core` always; `std` only in hosted
  environments).

Resolution diagnostics include the candidate set and the import chain. The
resolver never silently picks an unrelated symbol.

## Type model

Types are interned. A `Type::Id` is an index into a per-compilation `Types`
table; equality is structural and canonical.

```cpp
struct Type {
    enum class Tag : std::uint8_t {
        Error, Void, Bool, Char,
        Int, UInt, Float, String, Null,
        Pointer, Reference, Array, Slice,
        Function, Tuple, Struct, Union, Enum,
        Generic, TraitObject, Never
    };
    Tag tag = Tag::Error;
    Id ret = 0;
    Id pointee = 0;
    std::uint64_t length = 0;
    std::vector<Id> params;
    std::string name;
    // Proposed: signedness, bit width, float exponent/mantissa,
    // mutability, lifetime, layout, and ABI metadata.
};
```

Canonicalization rules:

- Primitive aliases (`i32`, `u64`, `f32`) canonicalize to their underlying
  types.
- Custom-width integers (`int<24>`, `uint<7>`) are first-class types with a bit
  width and defined modulo/two's-complement semantics.
- Custom floats (`float<5, 10>`, `float<19, 236>`) carry exponent and mantissa
  width; unsupported hardware operations are lowered by the backend.
- Pointers (`*const T`, `*mut T`) and references (`&T`, `&mut T`) are distinct.
- Arrays (`[T; N]`) have a compile-time length; slices (`[T]`) are
  pointer+length fat values.
- Function types include ABI, parameter modes, variadic marker, and calling
  convention.
- Generic types are not monomorphized in `Types`; they are instantiated by the
  monomorphizer into concrete type graphs.
- `Error` is the recovery type. It is compatible with everything to suppress
  cascades, but it never reaches code generation.

Layouts are computed by the `LayoutEngine` and attached to concrete types:

```cpp
struct Layout {
    std::uint64_t size = 0;
    std::uint32_t align = 1;
    std::uint32_t preferred_align = 1;
    std::vector<std::uint32_t> field_offsets;
    std::optional<std::uint32_t> discriminant_offset;
    std::uint32_t flags = 0; // packed, transparent, repr(C), zero-sized, ...
    core::Digest digest;
};
```

Layout rules:

- `[[repr(C)]]` uses the target C ABI layout algorithm.
- `[[packed]]` minimizes padding; unaligned field access is explicit.
- `[[align(N)]]` raises alignment; field-level alignment is honored.
- Unions have a size/alignment of their largest member and an active-field
  safety rule checked later.
- Enums carry an explicit representation; niche optimization is allowed only
  when the target ABI and language rules permit it.
- Zero-sized types have size 0 and alignment 1 unless explicitly overridden.
- Layout is target-dependent and part of the target-specific interface digest.

## Type checking

The checker walks declarations in dependency order. For each function body:

1. Push parameter and generic scopes.
2. Resolve local declarations and types.
3. Type each expression bottom-up with an optional expected type.
4. Apply coercions only where the language defines them:
   - numeric literal to a concrete integer/float type with range checking;
   - `&mut T` to `&T` at an explicit reborrow/coercion site;
   - array to slice, concrete to trait object, never to any type;
   - function item to function pointer.
5. Resolve overloads using argument types, expected return type, and visible
   declarations. Ambiguity is an error, never an arbitrary choice.
6. Check generic bounds after substituting the instance environment.
7. Check patterns for type compatibility, binding modes, and exhaustiveness.
8. Check `unsafe` operations: raw pointer dereference, transmute, inline asm,
   unchecked arithmetic, and FFI calls with unsafe contracts.
9. Check ABI compatibility at `extern "C"` boundaries and `repr(C)` types.
10. Emit the typed instruction/declaration mapping used by AIR lowering.

The checker does not infer ownership or lifetimes. It does record enough
information for the borrow checker: place expressions, borrow expressions,
moves, copy/drop capabilities, and call signatures with lifetime relationships.

## Symbols and identity

```cpp
struct Symbol {
    SymbolId id;
    std::string name;
    SymbolKind kind;       // Variable, Function, Type, Const, Static, Trait, ...
    Type::Id type;
    DefId def;             // canonical definition identity
    Visibility visibility;
    bool mutable_binding = false;
    bool generic = false;
    bool external = false;
    AbiKind abi = AbiKind::Cora;
};
```

`SymbolId` is a stable hash of `(package, module path, declaration path, kind)`.
`DefId` additionally distinguishes generic instances and local definitions. Both
are serializable and content-addressable. They must never be raw pointers,
vector indices that depend on declaration order, or addresses.

## Overload resolution

Overload candidates are collected from the current scope and explicit imports.
A candidate is viable if:

- arity matches, including optional/default parameters and variadics;
- each argument is convertible to the parameter type;
- generic bounds are satisfiable;
- the expected return type does not conflict;
- ABI/unsafe requirements are met.

Ranking is deterministic: exact match, then promotions/coercions, then generic
specialization, then variadic. A tie is an ambiguity diagnostic with all
candidates listed. There is no ADL and no search through unrelated namespaces.

## Comptime and generic discovery

Sema invokes the comptime evaluator for:

- array lengths and const generic arguments;
- `const` item initializers;
- attribute arguments;
- `cfg` predicates;
- enum discriminants;
- C macro constants exposed through the C importer.

After type checking a generic item's declaration, the monomorphizer records
concrete instances discovered from call sites, type aliases, layouts, vtables,
and exported symbols. Instance bodies are lowered to AIR only when needed. See
[`comptime.md`](comptime.md) and [`monomorphization.md`](monomorphization.md).

## Interface computation

`InterfaceBuilder` extracts everything a dependent module can observe:

- exported declarations and their canonical names;
- signatures, generic parameter lists, constraints, and ABI;
- visibility and re-exports;
- type definitions with target-specific layout digests;
- trait implementations and associated items;
- constants and their evaluated values;
- attributes that affect linkage, layout, or safety;
- generic function bodies that must be available for cross-crate
  monomorphization.

The interface digest excludes private bodies, source order that does not affect
resolution, absolute paths, and diagnostics. It includes everything that can
change dependent code. Dependents cut off when the digest is unchanged.

## Pass order

The current `PassManager` runs named passes over a CIR copy. The target order is:

```text
1. Import and module binding
2. Name resolution
3. Type declaration collection and recursive type validation
4. Layout computation
5. Function signature checking
6. Body checking
7. Comptime evaluation (queries on demand)
8. Generic instance discovery
9. Trait/constraint checking
10. Pattern exhaustiveness
11. C ABI validation
12. Interface construction and digest
```

Passes are pure functions over their inputs where possible. Each pass reports
whether it changed the module so incremental analysis can cut off early.

## Parallelism

- Modules are analyzed in topological order.
- Independent modules at the same graph level run in parallel.
- Within a module, declarations are checked in parallel after imports, type
  declarations, and signatures are available.
- Function bodies are independent once types and layouts are fixed.
- Comptime queries are memoized and can be evaluated in parallel if they do not
  form a cycle.
- The type table, symbol table, and interface builder use deterministic merge or
  synchronization; vector index order never depends on thread completion order.

## Cache and events

Sema publishes a `SemanticUnit` and `InterfaceManifest`. Cache key inputs:

```text
CIR digest, sema version, language edition, target data model + ABI digest,
feature/cfg digest, dependency interface digests, diagnostics policy,
target-specific layout rules
```

Events: `sema.started`, `sema.interface.ready`, `sema.completed`,
`sema.failed`, `sema.cutoff` (interface unchanged), and
`constraint.unsatisfied`.

## Files

| File | Role | Status |
| --- | --- | --- |
| `include/cora/Sema/Sema.h` | Orchestrator and type queries | Present |
| `include/cora/Sema/NameResolver.h` | Name/scope resolution | Present |
| `include/cora/Sema/TypeChecker.h` | Type checking | Present |
| `include/cora/Sema/Types.h` | Type table and canonicalization | Present |
| `include/cora/Sema/SymbolTable.h` | Scopes and symbols | Present |
| `include/cora/Sema/PassManager.h` | Named pass pipeline | Present |
| `include/cora/Sema/ComptimeEvaluator.h` | Constant evaluation | Present |
| `include/cora/Sema/Monomorphizer.h` | Generic instance discovery | Present |
| `include/cora/Sema/Layout.h` | Target layout engine | Proposed |
| `include/cora/Sema/Interface.h` | Interface manifest/digest | Proposed |
| `include/cora/Sema/Constraints.h` | Generic/trait constraint solver | Proposed |
| `src/cora/Sema/Sema.cpp` | Orchestrator implementation | Present |
| `src/cora/Sema/NameResolver.cpp` | Resolver implementation | Present |
| `src/cora/Sema/TypeChecker.cpp` | Checker implementation | Present |
| `src/cora/Sema/Types.cpp` | Type table implementation | Present |
| `src/cora/Sema/SymbolTable.cpp` | Symbol table implementation | Present |
| `src/cora/Sema/PassManager.cpp` | Pass manager implementation | Present |
| `src/cora/Sema/ComptimeEvaluator.cpp` | Evaluator implementation | Present |
| `src/cora/Sema/Monomorphizer.cpp` | Monomorphizer implementation | Present |
| `src/cora/Sema/Layout.cpp` | Layout engine | Proposed |
| `tests/Cora/Sema/Sema.test.cpp` | Semantic tests | Present |
