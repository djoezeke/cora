# MIR: machine intermediate representation

> Status: **Proposed**. `include/cora/MIR/MIR.h` is a placeholder. MIR lowering,
> legalization, register allocation, and target instruction selection are target
> design.

MIR is the backend-facing IR. It is typed, target-lowered, and close enough to
machine code that an LLVM, WebAssembly, C, or custom backend can emit bytes or
source without redoing ABI and layout decisions. MIR is **not** one of the two
principal language IRs: it carries no generics, lifetimes, or high-level safety
constructs.

## Responsibilities

- Lower AIR values/places to target-level values and stack slots.
- Apply the target data layout and ABI classification.
- Expand custom-width integers/floats into supported operations.
- Lower aggregate copies, drops, bounds checks, and runtime calls.
- Select target instructions for backends that do not consume LLVM IR.
- Allocate virtual registers and, for direct emitters, physical registers.
- Represent relocations, symbols, sections, and unwind information.
- Preserve debug locations through the lowering.

## Structure

```cpp
using MIRValueId = std::uint32_t;
using MIRBlockId = std::uint32_t;

struct MIRModule {
    core::Digest key;
    TargetTriple target;
    DataLayout layout;
    std::vector<MIRFunction> functions;
    std::vector<MIRGlobal> globals;
    std::vector<MIRSymbol> symbols;
    std::vector<MIRSection> sections;
    std::vector<Relocation> relocations;
    DebugInfo debug;
    bool verified = false;
};

struct MIRFunction {
    DefId def;
    std::string symbolName;
    CallingConvention cc;
    std::vector<MIRParam> params;      // ABI-classified, not source params
    std::vector<MIRValue> values;      // virtual registers, stack slots, constants
    std::vector<MIRBlock> blocks;
    std::uint32_t stack_size = 0;
    std::uint32_t flags = 0;           // naked, noreturn, cold, inline, ...
};

struct MIRBlock {
    MIRBlockId id;
    std::vector<MIRInst> instructions;
    MIRTerminator terminator;
    std::vector<MIRBlockId> predecessors;
    std::vector<MIRBlockId> successors;
};

enum class MIRValueKind : std::uint8_t {
    VirtualRegister, StackSlot, Immediate, GlobalAddress, FunctionAddress,
    Undef, ConstantPool
};
```

MIR instructions are target-neutral at the top (`Add`, `Load`, `Store`, `Call`,
`Br`, `Ret`), then may be replaced by target pseudos during instruction
selection (`X86_Lea`, `AArch64_AddShifted`, `Wasm_I32Load`, ...). A backend that
consumes LLVM IR can keep the neutral form; a direct emitter uses the selected
form.

## Lowering pipeline

1. **ABI classification.** Classify every parameter and return value according
   to the target ABI (SysV, AArch64 AAPCS, Win64, wasm C ABI, custom). Split
   aggregates into registers/stack as required.
2. **Layout materialization.** Replace AIR places with stack slots or address
   computations using the target layout. Insert padding and alignment.
3. **Legalization.** Expand operations the target does not support:
   - custom-width integers to masks/shifts or library calls;
   - custom floats to software routines or promoted hardware types;
   - 128-bit/256-bit arithmetic to multiword sequences;
   - unaligned accesses to byte/word sequences;
   - atomics to target atomic sequences or libcalls.
4. **Control-flow lowering.** Convert AIR blocks/phis into MIR blocks and
   branches. Preserve loop structure metadata for optimization.
5. **Call lowering.** Materialize arguments, variadic promotions, byval/sret
   pointers, and return slots. Record unwind/cleanup edges.
6. **Drop/cleanup lowering.** Expand drops into calls and conditional branches.
   Record unwind tables and landing pads where the target supports them.
7. **Bounds/null checks.** Lower to compare+branch+trap/panic or remove when AIR
   already proved them redundant.
8. **Instruction selection.** For direct emitters, select target instructions and
   addressing modes.
9. **Register allocation.** For direct emitters, allocate physical registers,
   insert spills/reloads, and rewrite stack slots.
10. **Assembly/object emission.** Emit relocations, sections, symbols, debug
    info, and unwind metadata.
11. **Verify.** Run the MIR verifier before emission.

## Target decisions

MIR records rather than guesses:

- pointer width and address space;
- endianness and alignment;
- data model (`LP64`, `LLP64`, `ILP32`, `ILP32E`);
- C ABI and calling convention;
- object format (ELF, Mach-O, COFF, Wasm);
- executable format and dynamic loader;
- atomic width/alignment guarantees;
- unwind model (DWARF, SEH, Wasm exceptions, none);
- TLS model;
- stack alignment and red zone;
- page size (for stack probing and guard pages);
- SIMD/vector feature set.

A target descriptor change is a different MIR cache key and a different output
directory.

## MIR passes

| Pass | Purpose |
| --- | --- |
| `Verify` | Structural and type invariants. |
| `LowerPhis` | Eliminate phis for direct emitters. |
| `Legalize` | Target operation expansion. |
| `Select` | Instruction selection to target pseudos. |
| `RegAlloc` | Graph-coloring or linear-scan allocation. |
| `PrologEpilog` | Frame setup, callee-save, stack probes. |
| `Relax` | Branch/relocation relaxation. |
| `Emit` | Object/source/assembly bytes. |
| `VerifyOutput` | Object magic, symbols, relocations, sections. |

Passes are deterministic and versioned. A backend may skip passes it does not
need (for example, LLVM performs its own register allocation), but it must
declare that in its capabilities.

## Verification

The MIR verifier checks:

- every value/block/symbol/relocation index is in range;
- virtual registers are defined before use on every path;
- stack slots have valid size/alignment and do not overlap illegally;
- each block has exactly one terminator and consistent successors;
- call signatures match the ABI classification;
- relocations reference valid symbols/sections and have valid addends;
- section flags and alignment match the target object format;
- debug locations are valid or explicitly absent;
- no target-specific instruction appears in a target-neutral MIR module.

An emitted object is verified independently: magic/format, symbol table,
relocation kinds, section alignment, and (where supported) architecture flags.

## Serialization and cache

`MIRArtifact` includes the target descriptor digest, data layout, functions,
globals, symbols, relocations, debug info, and the pass pipeline digest.

Cache key:

```text
optimized AIR digest, target descriptor digest, MIR schema, lowerer version,
pass pipeline digest, ABI/data-layout digest, codegen options
```

MIR artifacts can be emitted with `--emit mir`. They are intermediate and may be
discarded by cache GC, but they are valuable for backend debugging and
differential testing.

## Events

- `mir.started` -- codegen unit and target.
- `mir.lowered` -- function count, stack size, relocation count.
- `mir.pass.started` / `mir.pass.finished` -- pass and change counts.
- `mir.verified` -- verifier digest.
- `mir.failed` -- verifier/lowering error.

## Files

| File | Role | Status |
| --- | --- | --- |
| `include/cora/MIR/MIR.h` | MIR module/function/value model | Placeholder |
| `include/cora/MIR/Inst.h` | MIR instruction/terminator set | Proposed |
| `include/cora/MIR/Type.h` | Target-level types/layout | Proposed |
| `include/cora/MIR/Verifier.h` | MIR verifier | Proposed |
| `include/cora/MIR/Lower.h` | AIR-to-MIR lowering | Proposed |
| `include/cora/MIR/Legalize.h` | Target legalization | Proposed |
| `include/cora/MIR/RegAlloc.h` | Register allocation | Proposed |
| `include/cora/MIR/Emit.h` | Object/assembly emission | Proposed |
| `include/cora/MIR/MIRArtifact.h` | Serialized MIR | Proposed |
| `src/cora/MIR/Lower.cpp` | Lowering implementation | Proposed |
| `src/cora/MIR/Verifier.cpp` | Verifier implementation | Proposed |
| `src/cora/MIR/Passes/*.cpp` | MIR passes | Proposed |
| `tests/Cora/MIR/` | MIR tests | Proposed |
