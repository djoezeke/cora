# Parser stage

> Status: **Implemented** for the syntax supported by the current grammar.
> `cora::parser::Parser` accepts an `ast::AST&` and a parser `Config`; tokens
> and source bytes are already stored in that AST.

The parser uses recursive descent for declarations, statements, and types, and
Pratt/precedence-climbing parsing for expressions. It builds the flat,
index-based AST consumed by CIR lowering. It does not resolve names or check
types.

## Contract

```text
Lexer::lex() -> TokenList
        |
        v
AST.source + AST.tokens
        |
        v
Parser(AST&, Config)::parse()
        |
        +--> AST node columns and extra-data arena
        +--> declaration ranges
        +--> ParseError entries and Malformed nodes
```

The parser does not own or recreate the lexer, source manager, or diagnostic
engine. It resets the AST's node, extra-data, and parse-result state while
preserving the source and token list supplied by the caller. Error details,
including lexical error tokens, are recorded in `AST::errors`.

## Parsing strategy

- Recursive descent handles imports, functions, structs, declarations,
  statements, and types.
- Pratt parsing handles unary, binary, assignment, call, field, index, and
  initialization expressions according to the operator precedence table.
- The parser uses one-token lookahead, with bounded scans for ambiguous generic
  argument and `for` loop forms.
- Documentation tokens are retained in the token list and skipped as
  declaration/member trivia.
- Variable-length children are stored in `AST::extra_data`; nodes contain
  32-bit indices and compact payloads.

## Error recovery

Errors append `ParseError` records with a diagnostic ID, severity, span, and
message. Recovery synchronizes at statement, member, or top-level boundaries.
When an expected token is missing, the parser can delete one unexpected token
when the expected token follows immediately, replace a mismatched closing
delimiter, or insert a closing delimiter at a synchronization boundary.
Unexpected lexical or syntactic tokens become `Malformed` nodes, allowing
later declarations to be parsed. Diagnostics remain in `AST::errors` until
`reportDiagnostics` submits them to the shared diagnostic engine. The bounded
generic-argument lookahead provides contextual speculation. Configuration
`errorRecovery` controls whether parsing continues after the first error;
`maxErrors` caps recorded errors (`0` is unlimited).

## Configuration

- `errorRecovery`: continue after syntax errors and emit malformed nodes.
- `allowTopLevelExpressions`: allow expression statements and shorthand
  `name := value` declarations at file scope.
- `maxErrors`: maximum number of errors stored in the AST.

## Files

| File                           | Role                                       |
| ------------------------------ | ------------------------------------------ |
| `include/Cora/Parser/Parser.h` | AST-reference parser API                   |
| `include/Cora/Parser/Config.h` | Parser options                             |
| `src/Cora/Parser/Parser.cpp`   | Recursive-descent and Pratt implementation |
| `include/Cora/AST/AST.h`       | AST state and builder API                  |
| `tests/Cora/Parser/`           | Grammar, AST, and error-recovery tests     |
