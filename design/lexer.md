# Lexer stage

> Status: **Implemented**. `cora::lexer::Lexer`, `Token`, `TokenPool`,
> `TokenStream`, `StringInterner`, and incremental re-lexing exist and are
> tested under `tests/Cora/Lexer/`.

The lexer converts immutable source bytes into a compact token stream. It does
not build syntax, resolve names, or evaluate literals beyond storing their
payload. It is fully error tolerant: malformed input produces a diagnostic and
a recovery token, so the parser can continue.

## Contract

```text
SourceSnapshot (bytes + FileID)
        |
        v
Lexer (UTF-8, config)
        |
        +--> TokenStream (SoA columns)
        +--> StringInterner (identifiers, literal spellings)
        +--> diagnostics
        |
        v
TokenArtifact (cacheable)
```

The lexer never reads a file. It receives a `FileID` and obtains the source
from `SourceManager`, or receives an in-memory buffer for tests, REPL, and LSP.

## Token model

Present token columns:

```cpp
struct Token {
    enum class Tag : std::uint8_t { /* keywords, punctuation, literals, EOF */ };
    struct Loc { std::size_t start; std::size_t end; };
    Tag tag;
    Loc loc;          // byte offsets, end exclusive
    std::uint8_t flag;
    union {
        std::uint64_t int_val;
        double float_val;
        std::uint32_t interned_id;
        std::uint32_t error_id;
    };
};
```

`TokenPool` stores tags, starts, ends, flags, and values in five contiguous
arrays. `TokenStream` adds a cursor and a source association. This avoids
per-token allocation and lets the parser scan tags without touching payloads.

Token flags:

| Flag | Meaning |
| --- | --- |
| `TOKEN_AT_LINE_START` | The token is the first non-trivia token on a line. Used by directives, diagnostics, and future layout-aware constructs. |

The lexer does not emit whitespace or comments. It does emit an EOF token, and
`next()` returns EOF repeatedly so a parser can always look ahead safely.

## Scanning rules

- **Encoding.** Source is UTF-8. Invalid sequences produce a diagnostic and are
  skipped one byte at a time or replaced by an error token; the lexer never
  traps.
- **Identifiers.** Unicode XID-like identifier start/continue rules with a
  conservative ASCII fast path. Identifiers are interned; the token stores an
  interned id, not a `std::string`.
- **Keywords.** Recognized after identifier scanning through a static table.
  Strict and reserved keyword policy is described in [`keywords.md`](keywords.md).
- **Integers.** Decimal, binary, octal, and hexadecimal; `_` separators are
  accepted only between digits. Width/type suffixes (for example `u8`, `i24`,
  `u256`) are retained for semantic range checking rather than truncated in the
  lexer.
- **Floats.** Decimal and hexadecimal floats, exponent forms, separators, and
  suffix forms such as `f32`, `f64`, and custom widths. The lexer stores the
  host `double` bit pattern for the common case and keeps the spelling for
  exact recomputation where needed.
- **Strings and characters.** Escapes are decoded to a code point and validated;
  invalid escapes, unterminated literals, and embedded NUL policy are
  diagnostics. An unterminated literal still produces a token so the parser can
  report a useful syntax error.
- **Comments.** Line comments and nested block comments are trivia. Doc
  comments are preserved as trivia metadata, not as tokens; the parser attaches
  them to declarations.
- **Operators.** Maximal munch, with explicit handling for `:=`, `::`, `..`,
  `.=`, `.==`, `.! =`, shifts, and compound assignments.
- **Line starts.** Newlines and block-comment boundaries update the line-start
  state that produces `TOKEN_AT_LINE_START`.

The lexer has no context-sensitive mode. Raw strings, C fragments, and macro
bodies are lexed by their own sub-lexers in the stages that own them; the Cora
token stream never depends on parser feedback.

## Error recovery

Every error is local to a token or a short window:

- invalid UTF-8: diagnostic + skip/replace;
- invalid escape: diagnostic + emit the literal with a replacement value;
- digit separator misuse: diagnostic + keep the numeric value;
- unterminated string/char/block comment: diagnostic + emit the token at EOF;
- unknown byte: diagnostic + one-byte error token.

The lexer never throws. Diagnostics are submitted to `DiagnosticEngine`, which
is thread-safe. The token stream remains structurally valid: every token has a
start and end within the source, and EOF is always last.

## Incremental lexing

`Lexer::update(new_source, stream)` implements a bounded re-lex:

1. Compute the longest common prefix and suffix of the old and new source at
   line-safe boundaries.
2. Find a **fence** before the changed window where the lexical state is known
   (start of line, outside a block comment, outside a literal).
3. Re-lex from the fence through the new changed window.
4. Re-lex the tail until the old and new lexical states resynchronize.
5. Reuse unchanged prefix tokens and, when safe, suffix tokens with shifted
   byte offsets.
6. If resynchronization is not possible, fall back to re-lexing the tail only;
   never re-lex the prefix.

The result records prefix/suffix token counts, re-lexed bytes, and whether a
full re-lex was required. A full re-lex is correct and always available.

Correctness rules:

- A changed newline can change `TOKEN_AT_LINE_START` for following tokens; the
  fence is chosen before any token whose flag could change.
- A changed block comment or string can swallow the tail; the lexer detects this
  by rescanning until state equality or EOF.
- Reused suffix tokens must have identical tags, values, flags, and relative
  byte layout after the shift.
- The resulting token stream must be identical to a full lex of `new_source`.
  This is asserted by the incremental lexer tests.

## Cache artifact

`TokenArtifact` is proposed as the serialized cache form:

```cpp
struct TokenArtifact {
    core::Digest source_digest;
    core::Digest key;
    std::uint32_t file_id = 0;         // stable within a session
    std::string canonical_path;        // remapped, not absolute
    std::vector<Token::Tag> tags;
    std::vector<std::uint32_t> starts;
    std::vector<std::uint32_t> ends;
    std::vector<std::uint8_t> flags;
    std::vector<std::uint64_t> values;
    std::vector<std::string> strings;  // interned spellings
    std::vector<Diagnostic> diagnostics;
};
```

Key inputs:

```text
lexer version, grammar/lexer schema, source digest, file identity,
lexer options (accepted escapes, keyword set, limits), source kind
```

The artifact is written only after verifying that every token span is in range
and that the stream ends with EOF.

## Events

- `lex.started` -- file identity and source digest.
- `lex.completed` -- token count, changed window, reused prefix/suffix counts.
- `lex.failed` -- diagnostic count; the stream may still be usable.
- `stage.hit` / `stage.miss` -- emitted by the cache probe around the stage.

## Verification

The token verifier checks:

- token spans are monotonic by start offset except for zero-width recovery
  tokens, which are explicitly marked;
- every span is within `[0, source.size()]` and `start <= end`;
- EOF appears exactly once, last;
- interned string references are in range;
- line-start flags are consistent with the source's newline positions;
- the token count does not exceed the configured limit.

## Parallelism

One lexer instance owns one file. Files are independent, so the scheduler runs
them in parallel. The `StringInterner` is either per-file (then merged
deterministically) or sharded with a stable merge; it is never an unsynchronized
global map.

## Files

| File | Role | Status |
| --- | --- | --- |
| `include/cora/Lexer/Token.h` | Token tags, payload, flags | Present |
| `include/cora/Lexer/TokenPool.h` | SoA token storage | Present |
| `include/cora/Lexer/TokenStream.h` | Cursor and source association | Present |
| `include/cora/Lexer/TokenNames.h` | Stable token names for diagnostics | Present |
| `include/cora/Lexer/Interner.h` | String interning | Present |
| `include/cora/Lexer/Config.h` | Lexer options | Present |
| `include/cora/Lexer/Lexer.h` | Scanner and incremental API | Present |
| `include/cora/Lexer/TokenArtifact.h` | Serialized token artifact | Proposed |
| `src/cora/Lexer/Lexer.cpp` | Scanner implementation | Present |
| `src/cora/Lexer/Token.cpp` | Token helpers | Present |
| `src/cora/Lexer/TokenStream.cpp` | Stream implementation | Present |
| `src/cora/Lexer/Interner.cpp` | Interner implementation | Present |
| `tests/Cora/Lexer/Lexer.test.cpp` | Scanner tests | Present |
| `tests/Cora/Lexer/IncrementalLexer.test.cpp` | Incremental re-lex tests | Present |
| `tests/Cora/Lexer/Token.test.cpp` | Token layout/payload tests | Present |
| `tests/Cora/Lexer/TokenStream.test.cpp` | Cursor/backtracking tests | Present |
