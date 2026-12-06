# Diagnostics

> Status: **Core implemented; driver integration in progress**.
> `DiagnosticEngine`, `Diagnostic`, `DiagnosticBuilder`, `DiagnosticCodes`,
> `DiagnosticEmitter`, `DiagnosticConfig`, and `DiagnosticFlagParser` are
> implemented and tested under `tests/Cora/Diag/`. The text, JSON, and LSP
> emitters are implemented.

Diagnostics are part of the compiler contract. They are stable, precise,
thread-safe, and deterministic. A parallel build must produce the same messages
in the same order as a serial build.

## Current integration

- The compiler, `cora fmt`, and `cora vet` render lexer/parser diagnostics
  through the terminal emitter with source locations and snippets. Error
  diagnostics stop the pipeline before CIR generation; parser warnings do not.
- Compiler and `vet` semantic failures are routed through the diagnostic
  engine. Borrow-checker errors retain their CIR source spans; other legacy
  semantic/verifier errors may not yet have source spans.
- JSON and LSP emitters are available to library clients, but the command-line
  tools do not yet expose format-selection or diagnostic-flag options.

## Model

```cpp
enum class Severity : std::uint8_t { Note, Help, Remark, Warning, Error, Fatal };

struct Diagnostic {
    DiagID id;                  // stable code, independent of message text
    Severity severity;
    std::string message;
    core::SourceSpan primary;
    std::vector<DiagnosticNote> notes;
    std::vector<FixIt> fixes;   // optional machine-applicable edits
    std::vector<std::string> labels;
};
```

`DiagID` is the stable identity. The human message and formatting may change;
the code does not. Every diagnostic code is registered in `DiagnosticCodes.h`
with a severity default, a description, and a documentation anchor.

Severity policy:

- **Error** fails the unit. The compiler may continue analyzing independent
  declarations to report more errors.
- **Fatal** stops the current compilation phase or the process when recovery is
  unsafe.
- **Warning** is reported by default and can be denied/forced/allowed.
- **Remark/Note/Help** are informational and may be filtered.

## Source mapping

- Every span is `(FileID, start_offset, end_offset)`.
- `SourceManager` resolves spans to line/column on demand in UTF-8 and UTF-16.
- A diagnostic may point into a C header, a macro expansion, generated C, or a
  virtual file. A `SourceMap` records the logical origin and expansion chain.
- The primary span is required for source diagnostics. Internal/verifier
  diagnostics may use a zero/invalid span and must include a component name.
- Notes are ordered: primary cause, secondary cause, help, note.

## Threading

- `DiagnosticEngine::report` is thread-safe and buffers diagnostics.
- Workers never write directly to stdout/stderr.
- The engine flushes on `flush()`/`finish()`, so output is a deterministic batch.
- Counters (errors, warnings, suppressed, reported, skipped) are atomic and
  used for exit codes and summaries.
- Emitters are snapshotted under a mutex; a slow emitter does not block workers
  until flush.
- A diagnostic that is disabled by config is never formatted, avoiding
  allocation and preserving performance.

## Deterministic ordering

At flush:

1. Group by build/unit in canonical order.
2. Sort by `(canonical file path, start_offset, end_offset, severity rank, code,
   message)`.
3. Deduplicate identical diagnostics emitted by repeated analysis (for example a
   generic instantiated twice).
4. Keep notes/fix-its attached to their parent diagnostic.
5. Respect the diagnostic limit after sorting, not before, so the reported set
   is deterministic.

The sort uses canonical paths (build-root-relative), not absolute host paths.

## Formats

| Format | Use |
| --- | --- |
| Human | Terminal, with source snippets and colors when enabled. |
| JSON | Tooling, IDE, CI annotations. Stable schema with code, severity, spans, notes, fixes. |
| SARIF | Static-analysis ingestion (optional). |
| Null/quiet | Tests and embedded builds that only need counts. |

Example JSON shape:

```json
{
  "code": "err_use_after_move",
  "severity": "error",
  "message": "value moved here and used after move",
  "primary": {"file": "src/main.cora", "start": 120, "end": 126, "line": 9, "column": 5},
  "notes": [
    {"kind": "note", "message": "value moved here", "span": {"start": 90, "end": 96}}
  ],
  "fixes": []
}
```

## Configuration

- Per-code level: `allow`, `warn`, `deny`, `forbid`.
- Per-lint-group level: `unused`, `safety`, `style`, `performance`, `ffi`.
- CLI: `--diagnostic-format`, `--color`, `--error-limit`, `--max-errors`,
  `-Wcode`, `-Acode`, `-Dcode`, `-Fcode`.
- Manifest: `[lints]` table and per-target overrides.
- `--deny-warnings` turns warnings into errors at the summary boundary.
- `--error-limit` caps reported errors; the summary always reports the total
  count and whether the limit was hit.

Configuration is part of the compile key when it can change diagnostics stored
in a cached artifact. Purely presentation options (color, format) are not.

## Diagnostics in a parallel build

- Each unit receives its own buffered diagnostic stream or a thread-safe engine.
- A unit failure does not stop unrelated units. The build fails at the end with
  all reported errors.
- Errors from dependent units that were skipped are not invented. The summary
  lists the failed dependency.
- Internal verifier failures are reported with `ice_` codes and include the
  artifact key, stage, and offending index. They are never downgraded to
  warnings.
- Duplicate diagnostics from generic instances are attributed once to the
  original definition and once to each distinct use-site chain.

## C interop and generated code

- C header diagnostics use the original header path and span, with a note for
  the `#include` chain and macro expansion.
- A `_Static_assert` failure in imported C is reported at the assertion span with
  the target layout values.
- Generated C/LLVM/Wasm errors are mapped back to the Cora span that produced
  the construct when a mapping exists. Otherwise the diagnostic names the
  generated artifact and the tool that rejected it.
- Backend/tool output is parsed into structured diagnostics; raw tool stderr is
  retained only in verbose/debug logs.

## Caching diagnostics

A negative cache entry stores the diagnostics for a failed unit keyed by the
same inputs as a successful artifact. On a hit, the diagnostics are re-emitted
through the normal engine, preserving ordering and deduplication.

A positive artifact may also store warnings. The cache key includes the
diagnostic configuration when warnings are cached, so changing a lint level does
not reuse a diagnostic set that omitted the warning.

## Events

- `diagnostic.reported` -- code, severity, primary span (or a compact summary for
  high-volume builds).
- `diagnostic.flushed` -- counts by severity, limit state.
- `diagnostic.suppressed` -- code and reason (config, duplicate, limit).

The event payload is derived from the diagnostic; the diagnostic engine remains
the source of truth.

## Exit codes

The driver uses the engine's exit code:

- `0` if there are no errors (warnings are allowed unless denied);
- `1` if any error was reported;
- a transport/I/O failure uses the toolchain's `3`;
- an internal verifier failure uses `4`.

## Verification checklist

- Every emitted diagnostic has a registered code and valid span.
- Emitters never throw or write partial lines on failure.
- The same input produces the same text/JSON under different thread counts.
- Disabled diagnostics are not formatted.
- The error limit is deterministic.
- Sources with invalid UTF-8 still produce a diagnostic instead of crashing.
- Fix-its never overlap an unrelated edit without an explicit conflict marker.

## Files

| File | Role | Status |
| --- | --- | --- |
| `include/cora/Diag/Diagnostic.h` | Diagnostic/severity/note model | Present |
| `include/cora/Diag/DiagnosticCodes.h` | Stable code registry | Present |
| `include/cora/Diag/DiagnosticBuilder.h` | Fluent construction | Present |
| `include/cora/Diag/DiagnosticEngine.h` | Thread-safe ingest/flush | Present |
| `include/cora/Diag/DiagnosticEmitter.h` | Emitter interface/formats | Present |
| `include/cora/Diag/DiagnosticConfig.h` | Policy/levels | Present |
| `include/cora/Diag/DiagnosticFlagParser.h` | CLI flags | Present |
| `src/cora/Diag/Diagnostic.cpp` | Diagnostic model | Present |
| `src/cora/Diag/DiagnosticBuilder.cpp` | Builder implementation | Present |
| `src/cora/Diag/DiagnosticCodes.cpp` | Code table | Present |
| `src/cora/Diag/DiagnosticEmitter.cpp` | Emitter implementations | Present |
| `src/cora/Diag/DiagnosticEngine.cpp` | Engine implementation | Present |
| `src/cora/Diag/DiagnosticFlagParser.cpp` | Flag parsing | Present |
| `tests/Cora/Diag/` | Engine/config/emitter tests | Present |
