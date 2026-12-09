# Source-to-CIR design notes

This work completes lowering for the constructs used by `example/basic.cora`
and prints the generated CIR. It does not implement semantic analysis,
optimization, or machine-code generation.

## Current limitations

- **CIR values are untyped.** Types are retained as interned strings on
  parameters, stack slots, and functions, but operations do not carry or verify
  operand/result types. Invalid combinations can therefore pass CIR verification.
- **Control flow is only partially specified.** `loop`, `condbr`, and `block`
  are compact nodes containing instruction references, but there is no formal
  block/terminator model, CFG validation, phi/block-argument mechanism, or
  explicit execution rule for reevaluating loop condition expressions.
- **Lowering has narrow source coverage.** The current lowerer handles named
  functions, locals, basic expressions, assignments, conditionals, C-style
  `for`, and address/dereference operations needed by the examples. `while`,
  range-for, break/continue, defer, structs, arrays, field/index places, and
  many unary/assignment operators still need lowering.
- **Place and value rules are implicit.** Address-of, dereference, load, and
  store work for the supported pointer example, but the IR does not define a
  typed place abstraction or ownership/aliasing rules. More complex assignment
  targets are rejected.
- **Scopes are string-keyed maps.** Name resolution and duplicate/shadowing
  diagnostics are not part of lowering; unresolved identifiers are emitted as
  symbols. A resolved symbol table should be supplied by a semantic pass.
- **Literal decoding is incomplete.** Escape processing only covers a small
  subset, and character literals are limited to one byte. Numeric suffixes,
  arbitrary precision, and target-specific widths are not represented.
- **The “9-byte instruction” is logical, not physical.** Instructions are
  stored in two vectors (`tags` and `data`), and the rest of the CIR uses
  separate payload arrays and side tables. This is SoA storage, not a packed
  serialized instruction stream.
- **Source locations depend on an external declaration context.** The CIR
  side-table stores byte offsets but not file identities. Diagnostic consumers
  must retain the correct AST/source manager and declaration context.
- **Serialization is not yet a portable interchange format.** The reader and
  writer serialize native scalar representations; they need explicit byte
  order, bounded length checks, and compatibility/version tests before CIR
  files can be treated as durable cross-platform artifacts.

## Recommended next steps

1. Define typed CIR values and places, and verify operand/result types during
   construction or in `Verifier`.
2. Specify structured control-flow semantics (including loop condition
   reevaluation), or introduce explicit basic blocks, terminators, and block
   arguments. Add CFG validation before expanding control-flow lowering.
3. Move name/type resolution into a semantic pass and lower resolved symbol IDs
   instead of looking up source names in per-function string maps.
4. Implement remaining statement and aggregate forms in small groups, with
   source-to-CIR tests for each grammar construct.
5. Centralize literal decoding and preserve arbitrary Unicode scalar values and
   numeric suffix/type information.
6. Make source file identity and byte ranges part of CIR source metadata, then
   validate diagnostics against multi-file inputs.
7. Version serialization as an explicit portable format and fuzz malformed
   input handling before enabling cache reuse.
