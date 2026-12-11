# Source-to-CIR design notes

These notes describe the current source-to-CIR pipeline and the incremental
compilation layer. They supersede earlier limitations that predated typed CIR,
CFG metadata, expanded lowering coverage, and the
`Compilation`/`CompUnit`/`Module` architecture.

## Implemented

- **Flat front end.** `Lexer` is a single-pass cursor over a borrowed source
  view; scanning a token performs no heap allocation, and token locations are
  32-bit byte ranges. `AST` stores fixed 20-byte nodes in structure-of-arrays
  columns with 32-bit node, token, and extra-data indices; variable-length
  payloads live in one `extra_data` arena. `Parser` uses recursive descent for
  declarations and statements plus Pratt/precedence climbing for expressions,
  and stages every variable-length list in a reusable scratch stack before
  committing it contiguously to the tree.
- **Typed CIR.** `CIR::type_table` holds interned structural `TypeInfo`
  descriptions, and `CIR::value_info` records a type plus an `is_place` flag per
  instruction. `Verifier` checks operand and result types for arithmetic,
  comparisons, branches, loads, stores, casts, and address operations, and it
  rejects stores into values that are not places.
- **CFG metadata and validation.** Blocks and loops carry `BlockInfo` with a
  `TerminatorKind`, successor edges, and reserved block arguments.
  `CIR::validate_cfg` checks block reachability, edge targets, terminator
  placement, and loop termination.
- **Broad lowering coverage.** Lowering handles named functions, methods,
  prototypes, parameters, locals and `const` bindings, the parsed binary and
  compound-assignment operators, `if`/`while`/C-style `for`/range-`for`,
  `break`/`continue`, `defer` (reverse order at scope exit), structs with fields
  and methods, struct/array initializers, field and index places, and
  address/dereference operations. Unary `+` is the one parsed unary form that
  lowering still rejects.
- **Resolved symbol references.** When a `support::InternPool` is supplied,
  top-level names are emitted as `symbol_ref` instructions carrying canonical
  `SymbolId`s. Without a pool they remain textual `symbol` instructions.
- **Complete literal decoding and range checks.** Integer literals support
  prefixes, digit separators, and target suffixes, and suffixed values are
  checked against the declared width and signedness. Float literals support
  decimal, hexadecimal, and suffixes; string and character literals decode C
  escapes, octal, `\x`, `\u`, `\U`, and `\u{...}` with UTF-8 validation.
- **Compilation layer.** `core::SourceManager` provides stable file IDs, line
  tables, revisions, and thread-safe buffers. `support::InternPool` canonicalizes
  strings, symbols, types, comptime values, and the file dependency graph.
  `diag::DiagnosticEngine` buffers and renders rich diagnostics from workers.
- **Module and unit model.** `Module` owns package files, ordered search
  directories, a cache path, and explicit import links. `CompUnit` tracks a
  per-file `Unloaded -> Loaded -> Parsed -> Lowered -> Verified` state machine,
  resolves imports, builds a dependency-first order, detects cycles, and
  invalidates transitive importers. `Compilation` owns the shared services,
  registers roots, and runs serial or `JobScheduler`-parallel phases. The
  `cora` executable drives its multi-file pipeline through `Compilation`.
- **Serialization.** The CIR disk format writes the instruction stream, payload
  words, strings, lazy source records, and the typed-value/CFG/type tables.
  `Writer` verifies the CIR before writing.

## Current limitations

- **There is no semantic-analysis pass.** Local scopes are still
  `std::string`-keyed maps in `Lowerer`, so duplicate declarations, shadowing
  rules, and unresolved-name diagnostics are not enforced. Imports are resolved
  to file IDs only; selected-import syntax (`"m::{a, b}"`) is parsed and the
  selected names are retained on the import request and recorded as symbol
  dependencies, but imported declarations are not linked into the importer's
  CIR. Cross-file symbol/type resolution, visibility, overload resolution, and
  trait/generic checking are future work.
- **Type checking is best-effort metadata checking.** The verifier skips type
  checks when `value_info` is empty for compatibility, and treats `Invalid`,
  `Error`, and `Unknown` types as compatible with anything. Source-level
  conversions and numeric semantics are only partially modeled. A literal
  suffix stamps a CIR type and is range-checked against the declared width and
  signedness, but integer payloads are stored as `int64_t`, so positive `u64`
  literals above `INT64_MAX` are rejected rather than represented faithfully.
- **CFG block arguments are reserved but unused.** Lowering does not emit phi
  or block-argument values, and the verifier does not check dominance,
  use-before-definition, or edge argument counts. Ordinary blocks may fall
  through without an explicit terminator; only loops are required to terminate.
- **Some syntax is parsed but skipped during lowering.** `type` declarations
  (aliases) are ignored, and unsupported top-level declarations, statements, or
  expressions raise `LoweringError` rather than degrading gracefully. There are
  no source-level casts beyond the coercions inserted by lowering.
- **Literal support is host-width, not arbitrary precision.** Integers are
  limited to 64 bits and floats to `double`; decimal evaluation relies on the
  standard library. The decoder is Unicode-correct but does not implement
  arbitrary-precision comptime arithmetic or exact decimal rounding.
- **CIR storage is packed with side tables.** Instructions are contiguous
  9-byte records; payloads, strings, lazy locations, value metadata, CFG
  metadata, and types live in separate indexed vectors. Callers should reserve
  capacity before bulk emission to avoid growth allocations, and every internal
  reference is invalidated by reallocation of the corresponding vector.
- **Serialized CIR is single-file and versioned.** The disk header stores one
  `source_file_id` and one path, and each instruction stores a lazy start
  location, not a full span. Multi-file grouping lives in `CompUnit`; include,
  macro-expansion, and end-offset provenance are not represented. The owning
  reader/writer require a little-endian host, and compatibility across compiler
  versions and architectures is not yet covered by tests.
- **Firmware-style mapped access is read-only.** `CIRView` validates and reads a
  complete serialized image without copying, but the caller must keep the
  backing memory alive; the owning `Reader` copies sections into vectors.
- **There is no persistent cache.** `Module::cache_dir` and the
  `CompilationOptions` cache roots are plumbed through, but no parse or CIR
  artifacts are written or reused. Incremental state is in-memory only, so a
  fresh process reparses everything.

## Recommended next steps

1. Add a semantic pass that resolves names and types across modules, enforces
   visibility and shadowing, and feeds canonical declaration IDs into lowering.
2. Complete type semantics: aliases, explicit casts, conversion rules, wider
   integer payloads, and layout/ABI rules beyond struct field offsets.
3. Either consume block arguments/phi values or remove them, and extend the
   verifier with dominance and edge-argument checks.
4. Add disk caching keyed by source hash and dependency signatures, with
   cross-version, cross-architecture, and malformed-image fuzz coverage.
5. Generalize CIR source identity to a multi-file table and preserve full spans
   plus include/macro provenance.
6. Expose module roots, import search paths, and cache locations through CLI
   options so the `Module` model is user-configurable.
7. Extend lowering to type aliases, imported declarations, and any remaining
   grammar forms, with one source-to-CIR test per construct.
