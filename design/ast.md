# Abstract syntax tree

> Status: **Implemented** for the current node set. The AST uses Zig-inspired
> compact nodes, structure-of-arrays storage, and a separate extra-data arena.

The AST is an owned, index-based representation of syntax. It stores source
bytes and the token list used to parse them; it is not a typed IR or a stable
serialization format.

## Token and node layout

```cpp
struct Token {
    Tag tag;
    struct Loc { std::uint32_t start; std::uint32_t end; } loc;
};

struct Node {
    Tag tag;
    TokenIndex main_token;
    Data data;
};
```

`Token` contains no spelling, decoded literal, or lexer metadata. Token text is
a view into `AST::source`. `Node` references use 32-bit node, token, and
extra-data indices; index zero is reserved for the null node/list.

`TokenList` stores token tags and locations in independent columns.
`NodeList` stores node tags, main-token indices, and payloads in independent
columns. Both use `MultiArrayList` and avoid per-element heap allocation.

## AST contents

`AST` owns:

- `NodeList<> nodes`;
- `std::vector<NIndex> extra_data`, with index zero reserved;
- `lexer::TokenList<> tokens`;
- the source string and its `FileID`;
- the root node, parse errors, and top-level declaration ranges;
- first/last-token side tables for node spans.

Variable-length child lists, function parameters, struct initializer pairs,
and loop components are stored in `extra_data`. Nodes refer to these lists by
index and count. `AST::extra()` exposes a non-owning `IndexList`; it remains
valid only while the AST is not mutated.

## Node tags

Implemented groups include roots/imports, structs and functions, fields and
parameters, local declarations, blocks and control flow, literals, unary and
binary expressions, calls, field/index access, initializers, types, and the
`Malformed` recovery node. New tags must be handled by the parser, AST dumper
and validator, and CIR lowering where applicable.

## Invariants and operations

- Token locations are half-open byte ranges into `AST::source`.
- Node references and extra-data ranges are indices, not pointers.
- `AST::addNode()` appends a node and its token range; `addExtra()` appends
  child indices.
- `AST::span()` derives a source span from a node's first and last token.
- `AST::validate()` checks node, token, and extra-data references.
- `AST::dump()` prints a tree using token spellings from the owned source.

The parser fills the AST after the caller has assigned source bytes and tokens.
Consumers should retain indices rather than references across AST mutations.

## Files

| File | Role |
| --- | --- |
| `include/Cora/AST/Node.h` | Node tags, indices, and payload union |
| `include/Cora/AST/NodeList.h` | SoA node storage |
| `include/Cora/AST/AST.h` | AST state, ranges, and builder API |
| `src/Cora/AST/AST.cpp` | AST operations, dump, and validation |
| `tests/Cora/Parser/AST.test.cpp` | AST tests |
