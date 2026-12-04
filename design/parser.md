# Parser stage

> Status: **Implemented** for the current grammar subset. `cora::parser::Parser`
> is recursive descent plus Pratt expression parsing with a Zig-style AST,
> declaration ranges, and incremental reuse. Tests live under
> `tests/Cora/Parser/`.

The parser turns a token stream into an AST. It does not resolve names, check
types, evaluate generics, or expand macros. It is error tolerant and produces a
structurally valid AST even when the source has syntax errors.

## Contract

```text
TokenArtifact / TokenStream
        |
        v
Parser (recursive descent + Pratt, Config)
        |
        +--> AST (node columns, extra arena, token pool)
        +--> DeclInfo ranges
        +--> ParseError / diagnostics
        |
        v
AstArtifact (cacheable)
```

The parser reads a token stream from the lexer or a previous incremental run.
It never rereads the source file; spellings come from the token stream and
source association.

## Grammar organization

- Top level: imports, declarations, attributes.
- Declarations: functions, structs, fields, parameters, `let`, `const`,
  type aliases, and the planned enum/union/trait/impl/extern forms.
- Statements: blocks, expression statements, `if`, `while`, `for`, `return`,
  `break`, `continue`, `defer`, and the planned `match`, `unsafe`, `comptime`,
  and `asm` forms.
- Types: named, pointer, array, function, reference, generic application,
  optional, and lifetime-bearing forms in the planned grammar.
- Expressions: literals, identifiers, unary, binary, assignment, call, field
  access, index, array/struct initialization, parentheses, cast, and the
  planned borrow, dereference, match, closure, and macro invocation forms.

The parser is deliberately hand-written. It gives precise error recovery,
stable node ranges, and easy incremental boundaries. The grammar remains the
source of truth in [`grammer.ebnf`](grammer.ebnf) and the synchronized sample in
[`grammer.cora`](grammer.cora).

## Parsing strategy

- **Recursive descent** for declarations, statements, and types.
- **Pratt/precedence climbing** for binary and prefix/postfix expressions.
- **One-token lookahead** by default, with bounded backtracking only where the
  grammar is genuinely ambiguous (`<` in generic type arguments, declaration
  versus expression starts, C-style versus range `for`).
- **Declaration ranges** are recorded while parsing. Each `DeclInfo` stores its
  node range, extra-data range, token range, and byte range so incremental
  parsing can copy an entire declaration without walking it.
- **Node construction** goes through `AST::addNode`, `AST::addExtra`, and
  `AST::setNodeRange`, keeping the structure-of-arrays layout consistent.
- **No semantic decisions.** Whether `foo` is a type, value, or macro is not a
  parse question. The parser builds the syntactic form and lets CIR lowering and
  name resolution decide.

## Error recovery

Recovery is deterministic and local:

| Situation | Recovery |
| --- | --- |
| Missing `)`/`]`/`}` | Emit `Malformed` or close the node at the current token, record the expected token, continue. |
| Missing `;` | Record the diagnostic, do not consume the next token, continue at the statement boundary. |
| Invalid declaration start | Skip to the next top-level synchronization token, emit `Malformed`, continue. |
| Invalid expression token | Emit `Malformed` leaf and stop the current expression at the next lower-precedence boundary. |
| Unexpected EOF | Close all open nodes with zero-width ranges at EOF and emit one diagnostic per unclosed construct, capped by the diagnostic limit. |

Synchronization sets are explicit per context (top level, struct body, block,
parameter list, type argument list). Recovery never loops without consuming a
token or closing a node.

`AST::errors` stores `ParseError { severity, id, span, message }`. Diagnostics
are also forwarded to the diagnostic engine when configured; storing them in the
AST makes cache hits and incremental reparses deterministic.

## AST construction

- Every node has a `main_token`; leaf nodes use it for spelling and location.
- Variable-length children live in `AST::extra_data`; a node stores an
  `EIndex` and count.
- `NodeList` stores tag, main token, and a 12-byte payload in three columns.
- `AST::node_first_token` and `node_last_token` side tables provide O(1) spans.
- `DeclInfo` is the incremental unit. It records all ranges needed to copy a
  declaration into another AST with rebased indices.

The parser never exposes pointers into the token or node arrays. Consumers use
indices, which remain valid across vector growth because arrays are only
appended during a parse.

## Incremental parsing

`Parser::update(new_source)`:

1. Ask the lexer for an incremental token update.
2. If no token changed, return the existing AST and record `reused_ast`.
3. Map the changed token range to declaration ranges from `DeclInfo`.
4. Reuse declarations strictly before the changed region.
5. Reparse declarations that overlap the changed token range.
6. Reuse declarations after the changed region when their token and byte ranges
   can be shifted safely and their nodes do not reference reparsed declarations.
7. Rebase token, node, and extra-data indices in copied declarations.
8. Rebuild the root children/extra list.
9. Record counts for prefix/suffix declarations, reused/reparsed nodes and
   tokens, and whether a full parse was required.

Correctness rules:

- Reused declarations must be byte-identical in source after the edit, or their
  semantic references must be provably unaffected.
- A change in the root-level declaration list forces the root extra list to be
  rebuilt even when all declarations are reused.
- Reparsed declarations may change spans; any parent node that stores a span is
  rebuilt.
- The incremental result must equal a full parse in node tags, payloads, token
  references, spans, errors, and declaration ranges. Tests assert this.
- If the changed window cannot be mapped safely, fall back to a full parse.

## Parser configuration

`Parser::Config` controls:

- maximum node count, extra-data count, token count, and nesting depth;
- whether parse errors are stored in the AST, forwarded to diagnostics, or both;
- recovery mode (`Normal`, `RecoverAll`, `StopAtFirstError`);
- doc-comment attachment policy;
- grammar feature gates (edition, experimental syntax).

The same configuration is part of the AST cache key. A parser that accepts a
syntax extension must not reuse an AST produced without it.

## AST cache

Proposed `AstArtifact`:

```cpp
struct AstArtifact {
    core::Digest key;
    core::Digest token_digest;
    core::Digest ast_digest;
    ast::AST ast;                      // serialized node/extra/token columns
    std::vector<ast::DeclInfo> decls;
    std::vector<ast::ParseError> errors;
    ParserConfigDigest config;
};
```

Key inputs: token digest, parser version, grammar feature digest, recovery
policy, source identity, diagnostic policy (`parse errors stored` versus
forwarded) where it changes the AST.

The AST is serialized as columns, not as a pointer graph: tags, main tokens,
payloads, extra data, token columns, source bytes, decls, errors, and span side
tables. Deserialization rebuilds invariants and runs the AST verifier.

## Events

- `parse.started` -- file and token digest.
- `parse.completed` -- node/extra/token counts, declaration count, error count.
- `parse.incremental` -- reused/reparsed declaration and node counts.
- `parse.failed` -- parse errors; downstream stages may still run on a partial
  AST to produce more diagnostics.

## Verification

The AST verifier checks:

- every node index is in range; `NNull` is only used where allowed;
- every `main_token` is in range or `TNull`;
- every extra range lies inside `extra_data` and its entries are valid node or
  token indices as required by the node tag;
- every node's first/last token range is monotonic and inside the token pool;
- every declaration range is contiguous and non-overlapping with the next
  declaration's range (except zero-width EOF recovery nodes);
- parent/child range containment for nodes that store spans;
- the root is a valid `Root` node and its declaration list matches `decls`.

## Limits and denial of service

Parser limits are explicit and diagnostic:

- maximum nesting depth (prevents stack exhaustion);
- maximum nodes and extra entries per file;
- maximum token count from the lexer;
- maximum diagnostics per file.

Exceeding a limit fails the unit deterministically; the compiler does not
attempt to parse an unbounded input.

## Files

| File | Role | Status |
| --- | --- | --- |
| `include/cora/Parser/Parser.h` | Parser API and incremental result | Present |
| `include/cora/Parser/Config.h` | Parser options and feature gates | Present |
| `src/cora/Parser/Parser.cpp` | Recursive descent + Pratt implementation | Present |
| `include/cora/AST/AST.h` | AST storage and builder | Present |
| `include/cora/AST/Node.h` | Node tags and payload | Present |
| `src/cora/AST/AST.cpp` | AST operations and dump/validate | Present |
| `include/cora/Parser/AstArtifact.h` | Serialized AST artifact | Proposed |
| `src/cora/Parser/AstArtifact.cpp` | AST serialization | Proposed |
| `tests/Cora/Parser/Parser.test.cpp` | Grammar and recovery tests | Present |
| `tests/Cora/Parser/IncrementalParser.test.cpp` | Incremental reuse tests | Present |
| `tests/Cora/Parser/AST.test.cpp` | Node/extra/span invariants | Present |
