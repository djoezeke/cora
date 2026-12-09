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
- **CIR records are now physically packed, but payloads remain separate.**
  Instructions are contiguous 9-byte records, with variable payloads, strings,
  and 5-byte lazy source records in separate indexed sections. The owning
  representation uses vectors; reserve adequate capacity before emission to
  avoid growth allocations.
- **Mapped access is read-only and borrowed.** `CIRView` validates and reads a
  complete serialized image without copying or allocating, but the caller must
  keep the backing memory mapped/alive. The owning `Reader::read` still copies
  sections into vectors.
- **The disk format is versioned little-endian.** The writer and owning reader
  currently require a little-endian host. `CIRView` decodes the wire format
  explicitly, but the format still needs compatibility tests across compiler
  versions and architectures before cache files are treated as durable.
- **Source file identity is module-level.** CIR stores a file ID, path string,
  and per-instruction lazy location record. Multi-file modules and richer
  spans (end offsets, macro expansion/include provenance) need a file table and
  expanded source metadata.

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
6. Generalize the module-level source identity into a multi-file table and
   preserve end offsets, macro expansion, and include provenance.
7. Add mapped-file integration, cross-architecture serialization tests, and
   malformed-image fuzzing before enabling cache reuse.
