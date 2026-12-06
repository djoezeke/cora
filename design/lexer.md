# Lexer stage

> Status: **Implemented**. `cora::lexer::Lexer` accepts a source
> `std::string_view` and `Config`; it exposes pull-based `next()` and a `lex()`
> convenience that returns a `TokenList`.

The lexer is independent of files, source managers, and diagnostic engines.
Each token contains only a tag and a half-open byte span into the source. Token
spellings and literal text are recovered from that span.

## Contract

```text
source bytes + lexer::Config
        |
        v
Lexer::next()  -- repeated pull
        |
        +--> Token { tag, loc { start, end } }
        |
        +--> Lexer::lex() collects tokens in TokenList
```

`next()` returns one token at a time and returns EOF repeatedly after reaching
the end of the source. `lex()` appends the terminal EOF token and returns the
complete list. The caller owns the source for as long as it uses token spans.

## Token storage

```cpp
struct Token {
    enum class Tag : std::uint8_t { /* keywords, punctuation, literals, errors */ };
    struct Loc { std::uint32_t start; std::uint32_t end; };
    Tag tag;
    Loc loc;
};
```

`TokenList` is a structure-of-arrays `MultiArrayList<Token>`: tags and locations
are stored in separate columns. There are no per-token interned values, flags,
or owned strings.

## Scanning behavior

- ASCII and UTF-8 identifier spellings are scanned and classified as keywords
  when they match an ASCII keyword.
- Decimal, binary, octal, and hexadecimal integers and decimal floating-point
  forms (including leading-dot forms and common `f` suffixes) are recognized.
- Quoted string and character literals are scanned as source spans; invalid or
  unterminated forms produce error tags.
- Whitespace and ordinary line/block comments are skipped. Block comments may
  nest.
- Line (`///`, `//!`) and block (`/**`, `/*!`) documentation comments are
  returned as `T_DOC_COMMENT` tokens.
- Unknown characters, malformed numeric forms, invalid escapes, and unterminated
  comments/literals produce error tokens rather than diagnostics or exceptions.
- Operators use longest-match scanning. EOF is always the final token in a
  `TokenList`.

`Config::enableComments` controls whether line and block comment syntax is
treated as trivia. Whitespace is always skipped.

## Error recovery

Errors are represented by `T_ERR_*` tags with source spans. The parser can
therefore report lexical failures and continue building malformed AST nodes
without a lexer dependency on the diagnostic subsystem. Invalid quoted
literal contents are consumed through the closing quote; an unclosed
single-line literal synchronizes at its newline, and an unclosed block comment
synchronizes at EOF. Numeric and operator scanning consumes the longest
recognizable malformed token before returning its error tag. The lexer remains
usable after every error token.

## Files

| File                             | Role                                       |
| -------------------------------- | ------------------------------------------ |
| `include/Cora/Lexer/Token.h`     | Compact token tags and source locations    |
| `include/Cora/Lexer/TokenList.h` | SoA token storage                          |
| `include/Cora/Lexer/Config.h`    | Lexer options                              |
| `include/Cora/Lexer/Lexer.h`     | Pull-based lexer API                       |
| `src/Cora/Lexer/Lexer.cpp`       | Scanner implementation                     |
| `src/Cora/Lexer/Token.cpp`       | Token tag and display names                |
| `tests/Cora/Lexer/`              | Token, list, trivia, and error-token tests |
