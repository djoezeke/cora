# Cora Formatter (`cora fmt`)

## Architecture, Implementation & Integration Specification

You are a senior C++23 compiler engineer working on the Cora programming language compiler.

Your task is to **design, implement, test, and integrate a production-quality source formatter for Cora**, exposed through the `cora fmt` CLI command.

The formatter must integrate cleanly with the existing Cora compiler architecture, reuse existing infrastructure, preserve source semantics, support parallel formatting, and follow the project's established coding conventions.

Do not implement a standalone formatter disconnected from the compiler. First understand the existing codebase, then design the formatter around its current lexer, AST, diagnostics, source management, threading, and driver infrastructure.

---

# 1. Repository and Codebase Investigation

Before implementation, inspect the repository thoroughly.

Understand:

- Existing project structure and module boundaries.
- C++23 coding conventions and error-handling patterns.
- CMake targets and dependency relationships.
- Lexer and token representation.
- AST node hierarchy and source-location information.
- Parser error recovery and diagnostic infrastructure.
- Source file management and file I/O abstractions.
- Existing `ThreadPool`, `WaitGroup`, and per-thread scratch allocation infrastructure.
- CLI argument parsing and `CoraDriver` architecture.
- Existing tests and test infrastructure.

Identify reusable infrastructure before introducing new abstractions.

Produce a brief architecture assessment containing:

1. Relevant existing components.
2. Components that can be reused.
3. Missing infrastructure.
4. Proposed formatter module structure.
5. Potential integration risks.

Do not invent APIs or duplicate existing functionality without first checking the codebase.

---

# 2. Architectural Goals

The formatter must:

- Format Cora source code directly from source text, lexer tokens, and AST.
- Preserve program semantics.
- Produce deterministic and idempotent output.
- Preserve comments and formatting suppression regions.
- Support single-file and multi-file formatting.
- Support parallel formatting.
- Handle syntax errors safely.
- Avoid unnecessary allocations.
- Integrate with the existing compiler driver.
- Follow strict module dependency boundaries.

The formatter must not depend on compiler stages that are unnecessary for source formatting.

## 2.1 Strict dependency layering

Use the following dependency hierarchy:

```text
CoraSupport
    ↓
CoraBasic
    ↓
CoraParser
    ↓
CoraAST
    ↓
CoraFmt
    ↓
CoraDriver
```

Requirements:

- `CoraFmt` may depend on `CoraSupport`, `CoraBasic`, `CoraAST`, and `CoraParser`.
- `CoraDriver` may depend on `CoraFmt`.
- Lower-level libraries must never depend on `CoraFmt`.
- Avoid circular dependencies.
- Do not introduce dependencies on semantic analysis or backend components.

## 2.2 Explicitly excluded dependencies

The formatter must not depend on:

- `InternPool`
- `CIR`
- `AstGen`
- `Sema`
- Backend code generation
- Optimization passes

The formatter operates on source-level representations.

Do not pretty-print compiler IR or reconstruct source code from lowered representations.

---

# 3. Formatter Module Design

Create a dedicated `CoraFmt` library.

Suggested structure:

```text
lib/
├── CoraFmt/
│   ├── include/
│   │   └── cora/Tools/Fmt/
│   │       ├── FormatOptions.h
│   │       ├── FormatResult.h
│   │       ├── AutoIndentingStream.h
│   │       ├── Formatter.h
│   │       └── FormatStyle.h
│   ├── src/
│   │   └── cora/Tools/Fmt/
│   │       ├── Formatter.cpp
│   │       ├── AutoIndentingStream.cpp
│   │       ├── GapRenderer.cpp
│   │       ├── CommentHandler.cpp
│   │       ├── SuppressionHandler.cpp
│   │       ├── ImportFormatter.cpp
│   │       └── FormatStyle.cpp
│   └── tests/
│       └── cora/Tools/Fmt/
```

Adapt this structure to existing project conventions where necessary.

## 3.1 Public API

Design a small, stable public API.

Suggested interface:

```cpp
namespace cora::fmt {

struct FormatOptions {
    enum class IndentStyle {
        Space,
        Tab
    };

    enum class LineEnding {
        Auto,
        LF,
        CRLF
    };

    enum class TrailingComma {
        Preserve,
        Always,
        Never
    };

    enum class BraceStyle {
        SameLine,
        NextLine
    };

    IndentStyle indentStyle = IndentStyle::Space;
    LineEnding lineEnding = LineEnding::Auto;
    TrailingComma trailingComma = TrailingComma::Preserve;
    BraceStyle braceStyle = BraceStyle::SameLine;

    unsigned indentWidth = 4;
    unsigned lineWidth = 100;
};

struct FormatResult {
    std::string output;
    bool changed = false;
    bool success = true;
};

FormatResult format(
    SourceView source,
    const FormatOptions& options
);

}
```

Adjust the exact types to match the project's existing `SourceView`, string, error, and diagnostic abstractions.

Avoid exposing internal formatter implementation details through the public API.

---

# 4. Formatting Architecture

Implement formatting as a source-aware AST traversal system.

The intended flow is:

```text
Source File
    ↓
Lexer
    ↓
Token Stream
    ↓
Parser
    ↓
AST
    ↓
Formatter
    ├── AST Renderer
    ├── Gap Renderer
    ├── Comment Handler
    ├── Suppression Handler
    └── Formatting Rules
    ↓
Formatted Source
    ↓
Output Validation
    ↓
File / stdout
```

The formatter should use:

- Lexer tokens for lexical and source-boundary information.
- AST nodes for syntactic structure.
- Original source ranges for comments, whitespace, and suppression regions.

Do not use AST traversal alone to reconstruct all source trivia. Comments and whitespace may not be represented in the AST.

## 4.1 AST renderer

Implement an AST renderer that traverses the existing AST.

Requirements:

- Handle every supported AST node type.
- Use explicit formatting methods for node categories.
- Preserve source semantics.
- Use source locations to coordinate with original source text.
- Handle declarations, statements, expressions, types, fields, imports, and collection elements.
- Avoid duplicating parser logic.
- Avoid silently dropping unsupported syntax.

Make the renderer exhaustive where possible. When a new AST node is introduced, the formatter should make missing support visible during development.

If the existing AST cannot provide sufficient source ranges, document the limitation and introduce the smallest appropriate source-location enhancement.

## 4.2 AutoIndentingStream

Implement an output stream abstraction responsible for:

- Writing text.
- Tracking indentation depth.
- Applying indentation lazily at the beginning of lines.
- Tracking current output column.
- Managing line breaks.
- Managing indentation style and width.
- Handling line-ending configuration.

Suggested interface:

```cpp
class AutoIndentingStream {
public:
    void write(std::string_view text);
    void newline();

    void indent();
    void dedent();

    unsigned currentColumn() const;
};
```

Indentation should be emitted only when actual text is written to a new line.

### Display-width handling

Line width must use display columns rather than raw byte counts.

Account for:

- UTF-8 encoded text.
- ASCII characters.
- Tabs.
- Multibyte characters.
- Existing source text containing Unicode.

Do not assume that one UTF-8 byte equals one display column.

Use a consistent display-width policy throughout line wrapping.

---

# 5. Source Gap and Comment Preservation

Implement a parser-free `renderGap` component.

Its responsibility is to process source text between AST nodes and preserve meaningful trivia.

It must handle:

- Spaces.
- Tabs.
- Newlines.
- Blank lines.
- Leading comments.
- Trailing comments.
- Standalone comments.
- Consecutive comments.
- Documentation comments.
- Formatter directives.

The gap renderer must not attempt to parse Cora syntax.

It should operate on source ranges and lexer-provided comment information where available.

## 5.1 Comment preservation

Preserve comments and their logical attachment to surrounding syntax.

Examples:

```cora
// Module documentation

import std.io;

// Function documentation
fn main() {
    let value = 42; // trailing comment
}
```

The formatter must not:

- Drop comments.
- Move comments across unrelated declarations.
- Convert trailing comments into unrelated standalone comments.
- Break documentation comment associations.
- Change comment contents unless explicitly required by a documented formatting rule.

Preserve intentional blank-line separation where appropriate.

---

# 6. Formatting Suppression Directives

Implement source-aware formatting suppression.

Recognize these directives only when they occur inside actual lexer-recognized comments.

## 6.1 Disable and enable formatting

```cora
// cora-fmt: off

let    value=42;
fn    example( ){
return   value;
}

// cora-fmt: on
```

Requirements:

- Everything between `off` and the matching `on` must be emitted byte-for-byte.
- The formatter must continue traversing the AST while formatting is disabled.
- Formatting resumes after the matching `on`.
- Preserve nested or repeated directive behavior according to a clearly documented policy.
- Handle unmatched directives safely and report appropriate diagnostics or warnings.

Use a source-range-based suppression state machine.

Do not attempt to format suppressed text and then reconstruct it.

## 6.2 Skip the next node

```cora
// cora-fmt: skip
fn    preserve_this( ){ let x=1; }
```

The directive skips exactly the next eligible AST node.

Eligible nodes include:

- Declarations.
- Statements.
- Fields.
- Array elements.
- Call arguments.

Requirements:

- Determine the exact source range of the skipped node.
- Preserve its original bytes.
- Correctly handle surrounding commas, comments, and delimiters.
- Do not accidentally skip multiple nodes.
- Define deterministic behavior when no eligible node follows.

## 6.3 Ignore entire file

```cora
// cora-fmt: ignore-file
```

When this directive appears in the supported top-of-file location:

- Return the original source bytes.
- Do not perform formatting.
- Do not modify the file.
- Avoid unnecessary formatting work.

---

# 7. Core Formatting Rules

Implement a deterministic formatting policy.

## 7.1 Indentation

Support:

- Spaces.
- Tabs.
- Configurable indentation width.
- Consistent block indentation.

Default:

```text
Indent style: spaces
Indent width: 4
```

## 7.2 Line width

Default maximum line width:

```text
100 columns
```

Implement line wrapping for supported constructs, including:

- Function parameters.
- Function arguments.
- Arrays.
- Struct fields.
- Long expressions.
- Imports where appropriate.

Line breaking must not change operator precedence or expression semantics.

## 7.3 Braces

Support:

- Same-line opening braces.
- Next-line opening braces.

Default:

```cora
fn main() {
    // ...
}
```

## 7.4 Operator spacing

Normalize spacing around operators according to Cora grammar and precedence.

Examples:

```cora
let result = a + b * c;
let valid = x == y && enabled;
```

Do not modify operators inside strings, comments, or other lexical constructs.

## 7.5 Parentheses

Preserve necessary parentheses.

The formatter may remove redundant parentheses only when it can prove that doing so preserves the exact expression semantics.

Use AST precedence and associativity rather than textual heuristics.

When uncertain, preserve the original parentheses.

## 7.6 Trailing commas

Support:

- `Preserve`
- `Always`
- `Never`

Apply the selected policy to supported lists, including:

- Function arguments.
- Function parameters.
- Arrays.
- Struct fields.
- Other grammar-supported comma-separated constructs.

Do not remove commas required by Cora grammar.

For multiline constructs, define and test consistent trailing-comma behavior.

## 7.7 Import sorting

Implement deterministic import sorting.

Requirements:

- Sort imports according to a documented ordering policy.
- Preserve comments associated with imports.
- Preserve meaningful import grouping.
- Avoid moving imports across unrelated declarations.
- Do not change import semantics.

Do not sort imports when their comments or source structure make safe association ambiguous. Preserve original order in such cases.

---

# 8. Important Architectural Decisions

These decisions are mandatory design constraints unless repository investigation demonstrates a concrete incompatibility. Any deviation must be documented and justified.

## 8.1 AST preservation: normalized AST equivalence

The formatter must preserve the program's AST structure and semantics.

Do not require raw token-sequence equality because formatting legitimately changes whitespace, line breaks, and possibly redundant punctuation where the grammar permits it.

Use the following validation strategy:

1. Parse the original source.
2. Format the source.
3. Parse the formatted output.
4. Compare normalized AST representations.
5. Verify that the AST structure and semantic interpretation remain equivalent.

Normalization may ignore source locations and formatting-only differences, but must not ignore meaningful syntax.

Do not use semantic analysis or `CIR` as a formatter dependency merely to validate formatting.

Where normalized AST comparison is not yet available, implement a suitable syntax-level comparison utility in the test infrastructure.

## 8.2 Suppression: source-range state machine

Implement suppression using a dedicated source-range state machine.

Responsibilities:

- Track `off` and `on` directives.
- Identify exact suppressed byte ranges.
- Identify nodes skipped by `skip`.
- Detect file-level suppression.
- Preserve original bytes exactly.
- Coordinate suppression ranges with AST rendering.

The formatter must not depend on fragile string replacement or post-processing to implement suppression.

Define behavior for:

- Nested `off` directives.
- Repeated `on` directives.
- Unmatched `off`.
- Unmatched `on`.
- `skip` at end of file.
- Directives inside nested constructs.

Suppression must be deterministic and thoroughly tested.

## 8.3 File writes: atomic replacement

Never overwrite a source file while formatting is still in progress.

Use this workflow:

```text
Read original file
    ↓
Parse and validate
    ↓
Format in memory
    ↓
Compare formatted and original bytes
    ↓
If unchanged: do nothing
    ↓
Write temporary file
    ↓
Flush and close temporary file
    ↓
Atomically replace original file
```

Requirements:

- Leave the original file untouched if parsing or formatting fails.
- Avoid partially written source files.
- Preserve file permissions where supported.
- Use a temporary file in the same filesystem as the original where possible.
- Handle replacement failures safely.
- Clean up temporary files after failures.
- Do not rewrite unchanged files.

The exact replacement implementation must account for platform-specific filesystem behavior.

## 8.4 Display columns: UTF-8-aware width

Line wrapping must use display columns, not byte offsets.

Maintain a clear distinction between:

- Source byte offsets.
- UTF-8 code points.
- Display columns.

Source ranges must always use the correct byte-offset representation.

Do not use display columns as source indexes.

## 8.5 Trivia ownership: source ranges and comment attachment

Define how comments and whitespace are associated with AST nodes.

Use source ranges and lexer comment information to preserve:

- Leading comments.
- Trailing comments.
- Documentation comments.
- Comments between list elements.
- Comments around imports.

Do not assume all comments belong to the immediately preceding AST node.

When attachment is ambiguous, prefer preserving the original source ordering and text over aggressive rearrangement.

## 8.6 Formatting must be idempotent

Formatting already formatted source must not change it.

Required invariant:

```text
format(format(source)) == format(source)
```

The formatter must be deterministic regardless of thread scheduling or input file ordering.

## 8.7 Scratch memory and allocation strategy

Reuse the existing `PerThread` scratch buffers and arenas.

Requirements:

- Avoid unnecessary heap allocations.
- Avoid repeated temporary string construction.
- Reuse scratch storage where safe.
- Do not retain references to scratch memory beyond its lifetime.
- Ensure per-thread scratch state is not shared unsafely.
- Avoid introducing a global mutable formatter state.

The formatter must remain correct when multiple files are formatted concurrently.

---

# 9. Syntax Error Handling

Formatting must be syntax-aware.

If a file contains syntax errors:

- Do not format that file.
- Do not modify that file.
- Preserve the original file bytes.
- Report errors through the existing `DiagnosticEngine`.
- Continue processing other files where possible.

Do not silently produce incomplete or corrupted output.

For multi-file formatting, one invalid file must not prevent independent valid files from being formatted unless the user explicitly requests fail-fast behavior.

Ensure diagnostics include:

- File path.
- Source location.
- Relevant error message.
- Appropriate severity.

---

# 10. Parallel Multi-file Formatting

Use the existing:

- `ThreadPool`
- `WaitGroup`
- `PerThread` scratch infrastructure

Do not introduce another thread pool unless the existing implementation is demonstrably insufficient.

Requirements:

- Support concurrent formatting of independent files.
- Avoid shared mutable formatter state.
- Keep diagnostics thread-safe using existing infrastructure.
- Avoid concurrent writes to the same file.
- Ensure deterministic output.
- Ensure all tasks complete before the command exits.
- Propagate per-file failures correctly.

Design the implementation so the same formatting pipeline can be used for single-file and multi-file operations.

---

# 11. CLI Integration

Integrate `cora fmt` into the existing `CoraDriver`.

The formatter must be accessible through the normal compiler executable.

## 11.1 Supported invocation

```bash
cora fmt [options] [files/directories...]
```

If no path is provided, recursively discover `.cora` files from the current working directory.

Explicit file and directory paths must also be supported.

## 11.2 Required CLI options

```text
--check
--diff
--stdin
--exclude <glob>
--indent-style <space|tab>
--indent-width <number>
--line-width <number>
--line-ending <auto|lf|crlf>
--trailing-comma <preserve|always|never>
--brace-style <same-line|next-line>
```

Support repeatable `--exclude` patterns.

Validate option values and report clear errors for invalid arguments.

## 11.3 CLI behavior

### Normal formatting

```bash
cora fmt src/
cora fmt src/main.cora
```

Format files in place.

### Check mode

```bash
cora fmt --check src/
```

- Do not modify files.
- Report files that would change.
- Return a nonzero exit status when formatting changes are required.

### Diff mode

```bash
cora fmt --diff src/
```

- Do not modify files.
- Display unified diffs.
- Return an appropriate status when differences are found.

### Standard input

```bash
cat main.cora | cora fmt --stdin
```

- Read source from standard input.
- Format it.
- Write formatted source to standard output.
- Do not attempt to modify a source file.

### Exclusions

```bash
cora fmt --exclude "build/**" --exclude "vendor/**" .
```

Support repeatable glob exclusions and document glob matching behavior.

---

# 12. File Discovery and Performance

Implement efficient file discovery.

Requirements:

- Recursively discover `.cora` files when no explicit paths are supplied.
- Support explicit files and directories.
- Respect exclusion patterns.
- Avoid processing the same file multiple times.
- Handle inaccessible directories and files gracefully.
- Avoid following directory symlinks indefinitely.
- Provide useful diagnostics for discovery failures.

Do not load every discovered file into memory before formatting.

Use bounded concurrency and process files through the existing thread pool.

---

# 13. Testing Strategy

Testing is a core requirement, not a final optional step.

Implement a comprehensive formatter test suite.

## 13.1 Golden tests

Create input/output fixtures for:

- Functions.
- Structs.
- Enums.
- Imports.
- Variables.
- Expressions.
- Control-flow statements.
- Arrays.
- Function calls.
- Nested blocks.
- Comments.
- Documentation comments.
- Long expressions.
- Multiline constructs.

## 13.2 Suppression tests

Test:

- `off` and `on`.
- Nested directives.
- Unmatched directives.
- `skip`.
- Skipped declarations.
- Skipped statements.
- Skipped arguments.
- `ignore-file`.
- Directives inside nested constructs.
- Exact byte preservation.

## 13.3 Idempotence tests

For every relevant fixture:

```cpp
auto first = format(source, options);
auto second = format(first.output, options);

EXPECT_EQ(first.output, second.output);
```

## 13.4 AST equivalence tests

Validate:

```text
parse(original source)
    ≡
parse(formatted source)
```

Compare normalized AST structures and ensure formatting does not alter meaningful syntax.

## 13.5 Error handling tests

Test:

- Invalid syntax.
- Incomplete source.
- Invalid tokens.
- Malformed comments where relevant.
- Parser recovery behavior.
- Unwritable files.
- Temporary-file failures.
- File replacement failures.

Verify that failed formatting never damages the original file.

## 13.6 CLI integration tests

Test:

- Single-file formatting.
- Directory formatting.
- Recursive discovery.
- No-path behavior.
- Check mode.
- Diff mode.
- Standard input.
- Exclusion patterns.
- Invalid options.
- Multiple files with mixed success and failure.
- Parallel execution.

## 13.7 Fuzz testing

Add a formatter fuzz target where supported.

Useful invariants:

- No crashes.
- No out-of-bounds access.
- No invalid memory access.
- No infinite loops.
- Idempotence for successfully parsed inputs.
- AST equivalence after formatting.

---

# 14. Performance and Benchmarking

The formatter must be efficient for both small and large projects.

Measure:

- Single-file formatting time.
- Multi-file formatting throughput.
- Memory usage.
- Allocation count where practical.
- Parallel scaling.
- No-op formatting performance.
- File discovery overhead.

Optimize only after measuring.

Prioritize:

- Reuse of `PerThread` scratch memory.
- Minimal string allocations.
- Efficient source-range traversal.
- Efficient comment scanning.
- Bounded parallel work.
- Avoiding unnecessary file writes.
- Avoiding reparsing when a valid parsed representation can safely be reused.

Do not sacrifice correctness or maintainability for speculative performance improvements.

---

# 15. CMake and Build Integration

Add `CoraFmt` to the existing build system.

Requirements:

- Follow current target naming conventions.
- Define correct public and private dependencies.
- Export only necessary public headers.
- Keep implementation details private.
- Integrate formatter tests into the existing test setup.
- Ensure `CoraDriver` links against `CoraFmt`.
- Ensure other libraries do not acquire unnecessary formatter dependencies.

Verify that a clean configure and build succeeds.

---

# 16. Documentation

Document:

- Formatter architecture.
- Public API.
- Formatting defaults.
- All supported CLI flags.
- Suppression directives.
- Import sorting behavior.
- Comment preservation policy.
- Error handling.
- File replacement behavior.
- Supported and unsupported syntax.
- Known limitations.

Include practical examples:

```bash
cora fmt src/
cora fmt --check .
cora fmt --diff src/main.cora
cora fmt --indent-style tab --indent-width 2 src/
```

---

# 17. Implementation Milestones

Implement incrementally.

## Milestone 1: Repository audit and architecture

- Inspect existing infrastructure.
- Verify module dependencies.
- Identify AST and lexer requirements.
- Document architecture and implementation plan.

## Milestone 2: Core formatter infrastructure

- Create `CoraFmt`.
- Implement `FormatOptions`.
- Implement `FormatResult`.
- Implement `AutoIndentingStream`.
- Integrate source and diagnostic abstractions.

## Milestone 3: AST formatting

- Implement AST traversal.
- Format declarations.
- Format statements.
- Format expressions.
- Format types.
- Add initial golden tests.

## Milestone 4: Comments and suppression

- Implement `renderGap`.
- Implement comment preservation.
- Implement suppression state machine.
- Add suppression tests.

## Milestone 5: Formatting rules

- Implement line wrapping.
- Implement operator spacing.
- Implement parentheses handling.
- Implement trailing commas.
- Implement brace styles.
- Implement import sorting.

## Milestone 6: CLI and driver integration

- Add `cora fmt`.
- Implement file discovery.
- Implement check and diff modes.
- Implement stdin mode.
- Implement exclusion patterns.

## Milestone 7: Parallel formatting and safe writes

- Integrate existing thread pool.
- Implement bounded parallel processing.
- Implement atomic file replacement.
- Verify diagnostics and failure isolation.

## Milestone 8: Validation and optimization

- Add AST equivalence tests.
- Add idempotence tests.
- Add fuzz tests.
- Add benchmarks.
- Fix correctness and performance issues.

## Milestone 9: Documentation and completion

- Document usage and architecture.
- Verify clean builds.
- Run all relevant tests.
- Review dependencies and implementation quality.

---

# 18. Engineering Constraints

Follow these constraints throughout implementation:

1. Use C++23.
2. Follow existing Cora coding conventions.
3. Reuse existing infrastructure wherever possible.
4. Do not introduce unnecessary dependencies.
5. Do not duplicate lexer or parser functionality.
6. Do not depend on semantic analysis or IR.
7. Do not silently discard comments or unsupported syntax.
8. Never modify files that fail parsing or formatting.
9. Preserve suppressed source regions byte-for-byte.
10. Ensure deterministic and idempotent formatting.
11. Use existing threading infrastructure.
12. Keep public APIs minimal and stable.
13. Keep formatter implementation modular.
14. Add tests alongside each implementation milestone.
15. Document architectural deviations and their reasons.

---

# 19. Definition of Done

The task is complete only when:

- `CoraFmt` exists as an independent library.
- Dependency layering is correct.
- The formatter uses the existing lexer and AST.
- Supported Cora syntax is formatted correctly.
- Comments are preserved.
- Suppression directives work correctly.
- Formatting is deterministic and idempotent.
- Normalized AST equivalence is validated.
- Syntax errors leave source files untouched.
- Single-file and multi-file formatting work.
- Parallel formatting uses existing infrastructure.
- Atomic file replacement is implemented.
- Unchanged files are not rewritten.
- All requested CLI options work.
- Check, diff, and stdin modes work.
- CMake integration is complete.
- Golden, unit, integration, suppression, and idempotence tests pass.
- Documentation is complete.
- Clean builds and relevant existing tests pass.

---

# 20. Expected Deliverables

Provide:

1. Repository architecture assessment.
2. Formatter architecture and API design.
3. Complete `CoraFmt` implementation.
4. `CoraDriver` CLI integration.
5. CMake integration.
6. Comprehensive automated tests.
7. Performance benchmarks.
8. User and developer documentation.
9. Summary of modified and added files.
10. Build and test results.
11. Known limitations and recommended follow-up improvements.

## Final instruction

Work directly within the existing Cora repository.

Do not stop after producing an architecture proposal or pseudocode. Implement the formatter in working, testable increments.

Before changing code, inspect the repository and verify actual APIs, types, and dependencies. Do not assume the proposed file structure or interfaces already exist.

After each milestone:

- Build the affected targets.
- Run relevant tests.
- Fix regressions before continuing.
- Keep changes modular and reviewable.

Prioritize **correctness, source preservation, architectural consistency, maintainability, and performance**.

The final result should be a production-quality formatter that feels like a native part of the Cora compiler toolchain.
