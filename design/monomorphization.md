# Monomorphization

> Status: **Partial**. `cora::sema::Monomorphizer` discovers basic generic
> instances in CIR. Structural instance keys, cross-crate generic bodies,
> deterministic parallel specialization, and instance cache artifacts are
> target design.

Cora uses structural, ahead-of-time monomorphization. A generic item is checked
once against its bounds, then specialized for each concrete set of type, const,
and lifetime arguments. There is no runtime dictionary, boxing, or textual
template expansion.

## Goals

- Zero-cost generics with predictable code size.
- Deduplicated instances: identical argument sets produce one instance.
- Deterministic output regardless of parallel specialization order.
- Cross-crate generics without re-parsing source or textual includes.
- Explicit controls for code-size growth.

## Instance identity

```cpp
struct InstanceKey {
    DefId definition;                  // generic function/type/impl
    std::vector<TypeArg> type_args;    // canonical type digests
    std::vector<ConstArg> const_args;  // canonical value digests
    std::vector<LifetimeArg> lifetimes; // erased or region-kind-only
    AbiKey abi;                        // target data model/ABI where relevant
    core::Digest environment;          // trait/constraint environment
    core::Digest canonical() const;
};
```

Rules:

- Type arguments are canonical `Type::Id`s. Structurally equal types produce
  the same argument digest.
- Const arguments are evaluated `ConstValue`s, not source text or token trees.
- Lifetime arguments do not create separate code instances. They participate
  only when a lifetime affects layout, ABI, or a `const`/`where` clause; those
  effects are folded into the type/const/ABI key.
- The target data model and ABI are part of the key only when the instance's
  layout or calling convention can differ. A truly target-independent instance
  may be shared across targets.
- Trait/constraint environments are part of the key because they determine
  method resolution and associated types.

The definition plus canonical argument digest is the `InstanceId`. There must
never be two different instances with the same key.

## Generic environments

```cpp
struct GenericParam {
    GenericParamKind kind; // Type, Const, Lifetime, Pack
    std::string name;
    std::vector<Constraint> bounds;
    std::optional<ConstValue> default_value;
};

struct GenericEnv {
    DefId owner;
    std::vector<GenericParam> params;
    std::vector<GenericArg> args;
    std::vector<Constraint> obligations;
    const GenericEnv *parent = nullptr;
};
```

Substitution is capture-avoiding and total: every generic parameter in the
definition must have an argument before a body is lowered. Missing or ambiguous
arguments are diagnosed at the use site with the expected parameter list.

## Cross-crate generic bodies

A dependent crate can instantiate a generic from another crate only if it has
the generic body or a pre-instantiated implementation. Cora supports both:

1. **Body-carrying interfaces.** Generic function/type bodies are serialized in
   the CIR interface artifact when they are eligible for cross-crate
   instantiation (`pub` generics, `inline` generics, or explicitly exported
   instances). The body digest is part of the interface.
2. **Pre-instantiated instances.** The defining crate may publish concrete
   instances in its object/interface set for known uses. The consuming crate
   reuses the published instance when the key matches.

The default policy is body-carrying interfaces for `pub` generics. The policy is
recorded in the interface manifest and cache key. If neither body nor instance
is available, the compiler emits `err_generic_body_unavailable` instead of
guessing an ABI or silently falling back.

## Algorithm

1. **Collect roots.** Scan all reachable declarations, exported symbols,
   layouts, vtables, const evaluations, and C ABI boundaries for generic
   instantiations.
2. **Canonicalize arguments.** Resolve types, evaluate const arguments, erase
   or normalize lifetimes, and build the `InstanceKey`.
3. **Deduplicate.** Check the in-memory instance table and the persistent index.
   If the key is already present and its artifact is valid, reuse it.
4. **Check obligations.** Solve trait/constraint obligations for the instance
   environment. Failure is a diagnostic at the use site with the obligation
   chain.
5. **Substitute the body.** Clone the generic CIR body and replace generic
   parameters with arguments. Preserve source spans for diagnostics, with
   instantiation notes pointing to the use site.
6. **Lower to AIR.** Emit a concrete AIR function keyed by `InstanceId`.
7. **Recurse.** Discover new instances in the specialized body and append them
   to the worklist.
8. **Publish.** Write the instance artifact (specialized CIR/AIR, interface
   entries, symbol names, diagnostics) after verification.

The worklist is a deterministic priority queue ordered by canonical instance
key. Parallel workers may specialize different instances, but results are
merged in key order.

## Recursion and cycles

Recursive generic types are legal when the recursion is through an indirection
(pointer, reference, function pointer, or a type with a known layout). Direct
infinite layout recursion is an error with the cycle chain.

Recursive generic functions are allowed. The instance graph may contain cycles;
the worklist marks an instance as "in progress" and reuses the pending
`InstanceId` instead of recursing forever.

Mutually recursive instances are diagnosed with the full cycle if they cannot
terminate. The compiler imposes a deterministic instance-count limit to prevent
accidental exponential expansion; exceeding it is a diagnostic, not a hang.

## Code-size controls

- Structural deduplication: identical instances share one body.
- `inline` and `no_mono` attributes: request inlining or forbid instance
  emission at the definition or use site.
- Explicit instantiation lists for exported C ABI generics.
- Linker dead stripping and function-section garbage collection.
- Optional size-optimization mode that prefers sharing over specialization where
  semantics allow it.

The language never duplicates an instance merely because two call sites spelled
the same type differently.

## Cache

Versioned DAGs (V8-style): a `VersionedNode` in a `VersionedGraph`; unsaved output nodes of a linked graph commit their bytes to CAS. This is key architectural principle. Cache key:

```text
definition CIR digest, canonical argument digests, generic environment digest,
sema version, AIR schema, target data model + ABI digest, mono policy,
optimization/safety flags, dependency interface digests
```

`InstanceArtifact` contains:

- specialized CIR body (for debugging and downstream lowering);
- specialized AIR function(s);
- interface entries for exported instances;
- symbol name mapping and linkage names;
- diagnostics (including instantiation notes);
- verifier result.

Negative instance artifacts are cached with the same key and invalidated by any
key change.

## Determinism

- Instance order is by canonical key, never by discovery order or thread
  completion.
- Symbol names for instances use a stable mangling of the instance key, not a
  counter.
- The same instance across crates produces the same linkage name, so duplicate
  emission can be deduplicated by the linker.
- Diagnostics include a canonical instantiation backtrace: use site, definition,
  and argument bindings.

## Parallelism

- Instance specialization is per-instance and parallel after obligation
  solving.
- The instance table has a single-writer merge or a concurrent map with
  deterministic iteration for publication.
- A worker that discovers an instance already being specialized waits on its
  future rather than duplicating work.
- The scheduler deduplicates by `InstanceKey` across targets where the key is
  target-independent.

## Diagnostics

| Code | Meaning |
| --- | --- |
| `err_generic_arity` | Wrong number of generic arguments |
| `err_generic_arg_type` | Type argument does not satisfy a type parameter |
| `err_generic_const_arg` | Const argument is not evaluable or out of range |
| `err_generic_bound` | Constraint/trait obligation unsatisfied |
| `err_generic_body_unavailable` | Cross-crate body/instance not available |
| `err_generic_recursive_layout` | Infinite layout recursion |
| `err_generic_limit` | Instance-count/resource limit exceeded |
| `err_generic_duplicate` | Key collision with different content |

## Events

- `mono.root` -- a generic use site was discovered.
- `mono.instance.created` -- canonical key and definition.
- `mono.instance.reused` -- cache hit or in-flight deduplication.
- `mono.instance.verified` -- instance artifact passed verification.
- `mono.failed` -- obligation or limit failure.

## Files

| File | Role | Status |
| --- | --- | --- |
| `include/cora/Sema/Monomorphizer.h` | Instance discovery API | Present |
| `src/cora/Sema/Monomorphizer.cpp` | Current discovery implementation | Present |
| `include/cora/Sema/InstanceKey.h` | Canonical instance identity | Proposed |
| `include/cora/Sema/GenericEnv.h` | Generic parameters and substitution | Proposed |
| `include/cora/Sema/InstanceArtifact.h` | Cacheable specialized instance | Proposed |
| `src/cora/Sema/InstanceKey.cpp` | Canonical key/digest | Proposed |
| `src/cora/Sema/GenericEnv.cpp` | Substitution and obligation checking | Proposed |
| `tests/Cora/Sema/Monomorphization.test.cpp` | Instance/dedup/cycle tests | Proposed |
