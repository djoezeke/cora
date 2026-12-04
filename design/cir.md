# CIR: the Cora Intermediate Representation

> Status: **Partial**. `cora::cir::CIR`, `Body`, `Inst`, `InstList`,
> `TypeRefInfo`, `Param`, `Field`, `GenCir`, `CIRInput`, and `CIRArtifact`
> exist, along with AST-to-CIR lowering, declaration-key reuse, and binary
> serialization. The typed interface manifest, verifier, and full instruction
> set are target design.

CIR is the first of Cora's two principal IRs. It is a stable, serializable,
declaration-oriented representation of source syntax and declarations. It is
**untyped** in the sense that expressions and bodies still carry type syntax
rather than resolved semantic types. It is the boundary for separate
compilation, interfaces, and declaration-level incremental reuse.

## Why CIR exists

- It decouples the parser from semantic analysis and code generation.
- It can be serialized and cached without depending on AST pointer layout.
- It is the public interface artifact for a module or crate.
- It supports declaration-level reuse: a changed function body does not force
  every declaration in the file to be lowered again.
- It is target-independent except for conditional compilation, so multiple
  targets can share the same CIR when their `cfg` expansion matches.

CIR is intentionally not SSA. It preserves structured control flow, local
declarations, and source spans so diagnostics and later lowering remain precise.
The typed SSA form is AIR.

## Structure

```cpp
// Present, simplified.
struct CIR {
    std::vector<Body> bodies;
    std::vector<std::string> strings;
    std::vector<TypeRefInfo> types;
    std::vector<std::string> errors;
    std::vector<core::Digest> declaration_keys;
    core::Digest source_digest{};
    std::uint64_t revision = 0;
    std::size_t token_count = 0;
    std::size_t line_count = 0;
};

struct Body {
    std::string name;
    InstList insts;                    // index 0 is the null instruction
    std::vector<std::uint32_t> extra{ENull};
    std::vector<Param> params;
    std::vector<Field> fields;
    TIndex return_type = TNull;
    TIndex alias_type = TNull;
    std::vector<IIndex> roots;
    BIndex index = BNull;
    bool is_function = false;
    bool is_type_alias = false;
    bool is_extern = false;
};
```

A `Body` is one top-level declaration: a function body, a struct field list, a
type alias, an import unit, or a grouped declaration. Bodies are independent
cache units. Their order is stable and follows source order.

## Instruction model

`Inst` uses four generic operand slots (`a`, `b`, `c`, `d`), an operator token,
literal payloads, an interned name index, a type-reference index, an extra-list
reference, flags, and a source span.

Present tags:

| Group | Tags |
| --- | --- |
| Declarations | `StructDecl`, `FnDecl`, `LetDecl`, `TypeAlias`, `Import` |
| Statements | `Block`, `ExprStmt`, `If`, `While`, `ForC`, `ForRange`, `Return`, `Break`, `Continue`, `Defer` |
| Expressions | `Identifier`, `IntLit`, `FloatLit`, `StringLit`, `CharLit`, `BoolLit`, `NullLit`, `Unary`, `Binary`, `Assign`, `Call`, `FieldAccess`, `Index`, `ArrayInit`, `StructInit`, `Paren` |
| Recovery | `Malformed` |

Target additions are grouped by the stage that introduces them:

- safety: `Borrow`, `Deref`, `Move`, `Copy`, `Drop`, `UnsafeBlock`,
  `BoundsCheck`;
- generics/traits: `GenericParam`, `Constraint`, `Instance`, `TraitMethod`;
- patterns: `Match`, `Pattern`, `Binding`, `Guard`;
- C interop: `CImport`, `CExternDecl`, `CVariadicCall`, `CAbiCast`;
- comptime: `ComptimeBlock`, `ComptimeCall`, `ComptimeValue`;
- concurrency: `AtomicLoad`, `AtomicStore`, `AtomicRmw`, `Fence`.

Every new tag must define:

1. the meaning of each operand slot;
2. the extra-list layout (if any);
3. the type-reference or name payload;
4. whether it is allowed in a constant context;
5. its verifier rule;
6. its lowering to AIR.

## Type references

CIR does not own resolved semantic types. `TypeRefInfo` is a syntactic type:

```cpp
enum class TypeRefKind : std::uint8_t { Named, Array, Pointer, Function };

struct TypeRefInfo {
    TypeRefKind kind = TypeRefKind::Named;
    std::uint32_t name = TNull;      // Named
    TIndex element = TNull;          // Array/Pointer
    std::uint64_t length = 0;        // Array
    std::vector<TIndex> params;      // Function parameters
    TIndex result = TNull;           // Function result
    core::SourceSpan span{};
};
```

Target additions: reference mutability/region, optional, slice, generic
application, trait object, C-qualified types (`const`, `volatile`, `restrict`),
and inline assembly operand types.

Sema interns these into `sema::Type::Id` values and produces the typed unit.
CIR keeps the syntax because it is the cacheable interface between parsing and
analysis, and because different targets may resolve `usize`, `c_long`, or
layout differently.

## Public interface

CIR lowering and semantic analysis collaborate on two related artifacts:

1. **CIR bodies** -- structured declarations and function bodies.
2. **InterfaceManifest** -- the public, typed-enough surface needed by
   dependents: exported names, signatures, visibility, attributes, generic
   parameter lists, trait bounds, ABI declarations, and opaque layouts.

CIR lowering does not compute the typed manifest. Semantic analysis builds it
from the CIR plus dependency interfaces and publishes it as a separate artifact.
`CIRArtifact` records the manifest digest so a cache reader can discover the
interface without loading bodies. The digest is the early-cutoff signal: if it
is unchanged, dependents do not need to re-run semantic analysis or code
generation.

Proposed interface record:

```cpp
struct InterfaceEntry {
    SymbolId symbol;
    InterfaceKind kind;              // Function, Type, Const, Static, Trait, ...
    std::string linkage_name;
    core::Digest signature_digest;
    core::Digest body_digest;        // available for generics/inline
    Visibility visibility;
    AbiKind abi;
    std::vector<Attribute> attributes;
    std::optional<LayoutDigest> layout; // target-specific, keyed separately
};

struct InterfaceManifest {
    ModuleId module;
    core::Digest module_interface_digest;
    std::vector<InterfaceEntry> entries;
    std::vector<DependencyInterface> dependencies;
    LanguageEdition edition;
    Core::Digest schema;
};
```

The digest excludes absolute paths, timestamps, and declaration order that does
not affect name resolution. It includes every property that can change a
dependent's code: signature, visibility, layout, ABI, attributes, trait
implementations, and generic bounds.

## AST to CIR lowering

`AstGen` (`include/cora/AGen/ASTGen.h`) walks the AST and appends `Body`s:

1. Compute a declaration content key from the declaration's byte range.
2. If a previous CIR has the same key, copy the body and rebase its index.
3. Otherwise, lower the declaration:
   - emit parameters, fields, return type, and type syntax;
   - lower statements and expressions to structured `Inst`s;
   - intern names and literal spellings;
   - record source spans;
   - append the body root.
4. Publish declaration keys in source order.

Lowering is deterministic: the same AST produces the same body order, string
interning order, and extra-data layout.

Target lowering must handle:

- attributes and documentation comments;
- generic parameters and constraints;
- references, lifetimes, and borrow expressions;
- `unsafe`, `comptime`, `defer` with captures;
- match patterns and exhaustiveness placeholders;
- C imports and extern declarations;
- conditional compilation (`cfg`) with a target `cfg` digest.

## CIR verifier

Before a CIR artifact can be cached or consumed:

- magic, schema version, endianness, and section sizes are valid;
- every instruction index is in `[0, body.insts.size())`;
- index 0 is the null instruction and is never a root;
- every extra list is in range and its entries are valid for the owning tag;
- every type reference is in range;
- every string/name index is in range;
- every source span has a valid file id and `start <= end`;
- the declaration-key count matches the body count;
- body indices match their vector position;
- flags are in the allowed mask for the tag;
- a function body has a terminator on every reachable path where required;
- no instruction references a body that is not present.

The verifier returns a structured error with the body name, instruction index,
and a stable code. A failed verifier is never a cache hit.

## Serialization

`CIRArtifact` serialization is canonical and endian-independent:

```text
header: magic "CORA CIR", schema, flags, endianness, section table
section: source metadata + digest
section: string table
section: type table
section: body table (params, fields, extra, roots, flags)
section: instruction columns
section: declaration keys
section: diagnostics
section: interface digest + manifest reference
```

Requirements:

- no pointers, no host struct padding, no `std::string` ABI dependence;
- strings are length-prefixed UTF-8 and interned by first appearance;
- integers are little-endian in the canonical stream;
- the artifact digest is the SHA-256 of the canonical bytes;
- deserialization rejects trailing bytes, unknown required sections, duplicate
  indices, and out-of-range references;
- a schema change bumps the CIR cache schema, invalidating old artifacts.

`CIRArtifact` also stores human-readable dumps (`tokensDump`, `astDump`,
`cirDump`, `airDump`, `cSource`) for `--emit` and debugging. Dumps are derived
outputs and never affect the artifact's semantic digest.

## Incremental reuse

CIR has two reuse mechanisms:

1. **Declaration keys.** Each top-level declaration has a SHA-256 key of its
   source byte range. An unchanged declaration is copied from the previous CIR
   without re-lowering.
2. **Interface cutoff.** If the public interface digest is unchanged, dependent
   modules skip analysis even if a private body changed.

A declaration key must include everything that affects lowered CIR:

- declaration source bytes;
- language edition and grammar features;
- active `cfg` values;
- CIR lowering version and schema;
- any imported declaration that is resolved during lowering (usually none; name
  resolution happens later).

If a declaration's key collides with a different declaration, the compiler
treats it as a verifier failure, not as reuse.

## Cache

Proposed `CIRInput` fields:

```text
frontend version, CIR schema, language edition, target cfg digest,
module id, source digest, AST digest, frontend options,
generated-input digests, C header interface digests
```

The artifact contains the CIR, interface digest (referencing the separately
cached manifest), declaration keys, diagnostics, and dumps. Cache lookup can
return only the interface summary when the caller
does not need bodies; this is the fast path for dependent modules and object
cache probes.

## Events

- `cir.started` -- module, AST digest, active cfg.
- `cir.declaration.reused` -- declaration key and body index.
- `cir.completed` -- body count, reused/rebuilt declarations, interface digest.
- `cir.verify.failed` -- stable verifier code and offending index.

## Files

| File | Role | Status |
| --- | --- | --- |
| `include/cora/CIR/CIR.h` | CIR container, input, artifact | Present |
| `include/cora/CIR/Inst.h` | Instructions, bodies, type refs | Present |
| `include/cora/CIR/GenCir.h` | Lowering context and emit helpers | Present |
| `include/cora/CIR/ResLoc.h` | Result location abstraction | Present |
| `include/cora/CIR/Printer.h` | Debug printer | Present (skeleton) |
| `include/cora/AGen/ASTGen.h` | AST-to-CIR lowering | Present |
| `src/cora/CIR/CIR.cpp` | CIR implementation and serialization | Present |
| `include/cora/CIR/CIRVerifier.h` | CIR verifier | Proposed |
| `src/cora/CIR/CIRVerifier.cpp` | Verifier implementation | Proposed |
| `tests/Cora/CIR/` | CIR/lowering tests | Proposed |
