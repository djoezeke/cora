# AIR: typed analysis and optimization IR

> Status: **Partial**. `cora::air::AIRModule`, `AIRFunction`,
> `AIRInstruction`, `AIRPassManager`, and `SemanticAnalyzer` exist as a thin
> layer over CIR. Typed values, SSA verification, optimization passes, and AIR
> artifacts are target design.

AIR is the second of Cora's two principal IRs. It is a typed, target-independent
SSA representation of a single function or generic instance. It is the IR that
proves safety and performs most machine-independent optimization.

CIR answers "what did the source declare?" AIR answers "what does this function
compute, with which types and places?" MIR answers "how does this target execute
it?"

## Design principles

- **Typed.** Every value has a resolved semantic type and layout.
- **Explicit places.** Memory operations use `Place` projections, not opaque
  pointers, so moves, borrows, and drops are analyzable.
- **SSA values, mutable memory.** Scalar computations are SSA; memory is a
  separate state with explicit loads/stores and alias metadata.
- **Structured provenance.** Source spans survive lowering for diagnostics,
  debug info, and optimization remarks.
- **Target-independent.** No registers, stack slots, calling-convention
  registers, or target instruction encodings. Those belong to MIR.
- **Deterministic.** Value/block numbering and pass order are canonical.

## Structure

```cpp
using AIRValueId = std::uint32_t;
using AIRBlockId = std::uint32_t;
using AIRPlaceId = std::uint32_t;

struct AIRModule {
    core::Digest input{};
    core::Digest digest{};
    std::string moduleId;
    std::vector<AIRFunction> functions;
    std::vector<AIRType> types;          // interning view over sema types/layouts
    std::vector<std::string> errors;
    bool verified = false;
};

struct AIRFunction {
    DefId def;
    InstanceId instance;                 // null for non-generic functions
    std::string linkageName;
    std::uint32_t first_block = 0;
    std::uint32_t block_count = 0;
    std::vector<AIRValue> values;
    std::vector<AIRPlace> places;
    std::uint32_t flags = 0;             // unsafe, extern, variadic, inline, ...
};

struct AIRBlock {
    AIRBlockId id;
    std::vector<AIRInstruction> instructions;
    std::vector<AIRBlockId> predecessors;
    std::vector<AIRBlockId> successors;
    AIRTerminator terminator;
    core::SourceSpan span;
};
```

`AIRValue` is an SSA definition:

```cpp
struct AIRValue {
    AIRValueId id;
    sema::Type::Id type;
    AIRValueKind kind;       // instruction result, parameter, constant, undef
    AIRInstId definingInst;  // null for params/constants
};
```

`AIRPlace` is a memory location:

```cpp
struct AIRPlace {
    AIRPlaceId id;
    AIRPlaceBase base;              // local, static, argument, temporary
    std::vector<AIRProjection> projections; // field, index, deref, downcast
    sema::Type::Id type;
    core::Digest aliasClass;        // coarse alias metadata from the checker
};
```

## Instruction set

AIR instructions are grouped by effect. The verifier defines the exact operand
and type rules for each tag.

| Group | Instructions |
| --- | --- |
| Constants | `ConstInt`, `ConstFloat`, `ConstBool`, `ConstNull`, `ConstString`, `ConstAggregate` |
| Arithmetic | `Add`, `Sub`, `Mul`, `Div`, `Rem`, `Neg`, `FNeg` |
| Bitwise | `And`, `Or`, `Xor`, `Not`, `Shl`, `Shr` |
| Comparison | `Eq`, `Ne`, `Lt`, `Le`, `Gt`, `Ge` |
| Casts | `IntCast`, `FloatCast`, `BitCast`, `PtrCast`, `Transmute` (unsafe) |
| Memory | `Alloca`, `Load`, `Store`, `MemCopy`, `MemSet`, `Gep` (unsafe) |
| Aggregates | `AggregateInit`, `Extract`, `Insert`, `ArrayInit`, `StructInit`, `UnionInit` |
| Control | `Br`, `CondBr`, `Switch`, `Return`, `Unreachable`, `Phi` |
| Calls | `Call`, `CallIndirect`, `Intrinsic`, `VariadicCall` |
| Safety | `BoundsCheck`, `NullCheck`, `AlignmentCheck`, `Drop`, `InitCheck` |
| Concurrency | `AtomicLoad`, `AtomicStore`, `AtomicRmw`, `Fence` |
| Runtime | `Panic`, `Unwind`, `Defer`, `Trap` |
| Compile-time | `ConstEval`, `TypeOf`, `LayoutOf`, `SizeOf`, `AlignOf` |

Target additions such as SIMD, saturating arithmetic, and custom float
operations are introduced only when the language exposes them. A backend that
cannot lower an AIR instruction must fail with a capability diagnostic; it may
not silently emulate it with different semantics unless the language defines the
emulation.

## SSA and memory rules

- Every `AIRValue` is defined exactly once and dominates every use.
- Block parameters/phi nodes are explicit; there are no implicit stack values.
- Memory starts as initialized locals, arguments, and static objects.
- A `Load` reads a place; a `Store` writes a place. The borrow checker has
  already proven safe aliasing, so AIR carries only coarse alias classes for
  optimization.
- `Drop` is explicit after drop elaboration. Optimization may remove it only
  when it proves the value is not observable (for example, a trivially
  destructible type).
- `BoundsCheck` may be removed by the optimizer only when it proves the index is
  in range for the same allocation and length.
- `Unsafe` operations retain an `unsafe` flag and source span even after
  optimization so diagnostics and audits remain meaningful.

## Lowering from typed CIR

1. Create AIR parameters from function parameters and the return place.
2. Lower each local declaration to an `Alloca` or an SSA value when it is
   scalar and non-escaping.
3. Lower expressions in evaluation order. Use result locations from CIR to
   avoid unnecessary temporaries.
4. Lower structured control flow to basic blocks with explicit terminators.
5. Materialize aggregate initialization field by field.
6. Insert explicit `Drop` and `Defer` operations according to scope exits.
7. Insert safety checks required by the language (`BoundsCheck`, `NullCheck`,
   alignment checks) with source spans.
8. Run the AIR verifier before any analysis or optimization.

The lowering must not duplicate side effects. If CIR evaluation order is
observable, the AIR order preserves it.

## Verifier

The AIR verifier checks:

- every value, block, place, and instruction index is in range;
- SSA dominance and single definition;
- type correctness of every operand and result;
- terminator presence and successor/predecessor consistency;
- place projection validity for the base type;
- call signature/ABI/unsafe compatibility;
- drop/init state consistency at block boundaries;
- `Phi`/block-parameter arity and type agreement;
- no use of a value after its block is unreachable;
- no target-specific construct in target-independent AIR.

A verified AIR module is marked with a digest of the verifier and the exact
schema. The safety stage refuses to run on unverified AIR.

## Pass pipeline

The AIR pass manager is deterministic and reports changes for early cutoff.
Proposed pipeline:

| Order | Pass | Purpose |
| --- | --- | --- |
| 1 | `Verify` | Enforce AIR invariants. |
| 2 | `LowerAggregates` | Normalize aggregate construction/extraction. |
| 3 | `Mem2Reg` | Promote non-escaping allocas to SSA. |
| 4 | `Sroa` | Split aggregates into scalar fields. |
| 5 | `SimplifyCfg` | Remove unreachable/empty blocks, merge chains. |
| 6 | `ConstFold` | Fold pure constant operations. |
| 7 | `Sccp` | Sparse conditional constant propagation. |
| 8 | `InstCombine` | Algebraic simplification and canonicalization. |
| 9 | `Dce` | Remove dead pure instructions and values. |
| 10 | `Inline` | Inline small/annotated functions with cost limits. |
| 11 | `DropElaboration` | Lower drop flags and conditional drops. |
| 12 | `BoundsCheckElimination` | Remove provably redundant checks. |
| 13 | `Licm` | Loop-invariant code motion. |
| 14 | `LoopSimplify` | Canonical loop form for later passes. |
| 15 | `Unroll` | Bounded unrolling when profitable. |
| 16 | `Verify` | Re-verify after optimization. |

Passes are versioned. The pipeline digest is part of the AIR optimization cache
key. A pass that changes semantics is a compiler bug, not a cache invalidation
strategy.

## Debug information

- Every AIR instruction may carry a source span and an inline stack.
- Local variable names and types are preserved until MIR lowering.
- Optimization passes update debug locations rather than dropping them.
- `--emit air` prints stable value/block names and types for diffing.
- Debug info is emitted by the backend; AIR only carries the semantic mapping.

## Serialization and cache

`AIRArtifact` includes:

```text
header: schema, endianness, flags
module: input digest, target-independent type/layout digest, flags
function table
value table
place table
block table
instruction columns
source span/debug tables
diagnostics
verifier digest
```

Cache key:

```text
typed CIR body digest, instance key, AIR schema, AIR lowering version,
type/layout digest, safety/optimization mode, dependency interface digests
```

For the optimized AIR cache, the key additionally includes the pass pipeline
digest and optimization level. Negative artifacts are cached for verified
failures.

## Events

- `air.started` -- function/instance.
- `air.verified` -- verifier digest and instruction count.
- `air.pass.started` / `air.pass.finished` -- pass name, changes, time.
- `air.completed` -- AIR digest, optimized flag.
- `air.verify.failed` -- stable verifier code and index.

## Files

| File | Role | Status |
| --- | --- | --- |
| `include/cora/AIR/AIR.h` | Module/instruction/pass manager | Present (thin) |
| `src/cora/AIR/AIR.cpp` | Semantic analyzer/pass manager skeleton | Present |
| `include/cora/AIR/Type.h` | AIR type view | Placeholder |
| `include/cora/AIR/Value.h` | AIR values/places | Placeholder |
| `include/cora/AIR/Verifier.h` | AIR verifier | Placeholder |
| `include/cora/AIR/Liveness.h` | Liveness/dominance | Placeholder |
| `include/cora/AIR/Legalize.h` | Target-independent legalization | Placeholder |
| `include/cora/AIR/Printer.h` | Stable AIR printer | Placeholder |
| `include/cora/AIR/AIRArtifact.h` | Serialized AIR artifact | Proposed |
| `src/cora/AIR/Verifier.cpp` | Verifier implementation | Proposed |
| `src/cora/AIR/Passes/*.cpp` | Optimization passes | Proposed |
| `src/cora/AIR/AIRArtifact.cpp` | Serialization | Proposed |
| `tests/Cora/AIR/` | AIR tests | Proposed |
