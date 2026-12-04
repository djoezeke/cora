# Abstract syntax tree

> Status: **Implemented** for the current node set. The AST is a Zig-style
> structure-of-arrays tree with a separate extra-data arena, token pool,
> declaration ranges, span side tables, and incremental copying.

The AST is a compact, index-based representation of source syntax. It is not a
typed IR and it is not a stable interface format. It exists to support parsing,
incremental re-parsing, diagnostics, formatting, and lowering to CIR.

## Memory layout

```cpp
struct Node {
    enum class Tag : std::uint8_t { /* see below */ };
    using NIndex = std::uint32_t;
    using TIndex = std::uint32_t;
    using EIndex = std::uint32_t;
    static constexpr NIndex NNull = 0;
    static constexpr EIndex ENull = 0;
    static constexpr TIndex TNull = UINT32_MAX;

    Tag tag = Tag::Malformed;
    TIndex main_token = TNull;
    union Data {
        NIndex lhs;
        NIndex rhs;
        struct { NIndex lhs; NIndex rhs; } node_and_node;
        struct { NIndex lhs; TIndex rhs; } node_and_token;
        struct { EIndex at; std::uint32_t count; } extra_data;
        struct { NIndex type; NIndex init; } let_decl;
        struct { NIndex cond; NIndex then_body; } cond_then;
        struct { NIndex cond; NIndex then_body; NIndex else_body; } cond_then_else;
        struct { NIndex callee; EIndex args; std::uint32_t arg_count; } call;
        struct { NIndex type; EIndex fields; std::uint32_t field_count; } struct_init;
        struct { EIndex params; std::uint32_t param_count; NIndex body; } fn_decl;
        struct { EIndex parts; std::uint32_t part_count; NIndex body; } for_c;
        struct { NIndex binding; NIndex iterable; NIndex body; } for_range;
        struct { NIndex base; TIndex field; } field_access;
        struct { NIndex type; NIndex default_value; } param;
        std::uint32_t error;
    } data{};
};
```

`Node` is at most 24 bytes and typically 20 bytes. `NodeList` stores tags, main
tokens, and payloads in three independent contiguous arrays so a parser can scan
tags without pulling payloads through the cache.

`AST` owns:

- `NodeList nodes`;
- `std::vector<NIndex> extra_data` (index 0 reserved for empty);
- `lexer::TokenPool tokens`;
- `std::string source`;
- `core::FileID file_id`;
- root node, parse errors, declaration ranges;
- `node_first_token` and `node_last_token` side tables;
- no pointers into its own storage.

## Node tags

Present tags are grouped as follows.

| Group | Tags |
| --- | --- |
| Root/import | `Root`, `ImportDecl` |
| Declarations | `StructDecl`, `FieldDecl`, `FnDecl`, `Param`, `LetDecl`, `ConstDecl`, `TypeDecl` |
| Statements | `Block`, `ExprStmt`, `IfSimple`, `IfFull`, `While`, `ForC`, `ForRange`, `Return`, `Break`, `Continue`, `Defer` |
| Literals | `IntLit`, `FloatLit`, `StringLit`, `CharLit`, `BoolLit`, `NullLit` |
| Expressions | `Identifier`, `Unary`, `Binary`, `Assign`, `Call`, `FieldAccess`, `IndexExpr`, `ArrayInit`, `StructInit`, `Paren` |
| Types | `TypeName`, `TypeArray`, `TypePointer`, `TypeFn` |
| Recovery | `Malformed` |

Target additions, required by the language design and safety model but not yet
implemented:

| Group | Proposed tags |
| --- | --- |
| Declarations | `EnumDecl`, `EnumVariant`, `UnionDecl`, `TraitDecl`, `ImplDecl`, `ExternBlock`, `MacroDecl`, `ModDecl`, `UseDecl` |
| Statements | `Match`, `UnsafeBlock`, `ComptimeBlock`, `Asm`, `Yield`, `Try`, `Defer` with capture |
| Expressions | `Borrow`, `Deref`, `Cast`, `Range`, `Closure`, `MacroCall`, `Await`, `ComptimeExpr`, `CImport` |
| Types | `TypeReference`, `TypeOptional`, `TypeGeneric`, `TypeUnion`, `TypeNever`, `TypeInfer` |
| Attributes | `Attribute`, `AttributeList` (or an attribute side table) |

Adding a tag is a grammar and parser change. It must also update the AST
serialization schema, the dumper, the incremental copy switch, the CIR lowering
switch, and the tests.

## Extra data

Variable-length payloads are stored in `AST::extra_data`:

- child node lists (block statements, struct fields, call arguments);
- parameter lists (with the return type as the final entry, a compact Zig-like
  convention);
- `StructInit` field name/value pairs (name tokens alternate with value nodes);
- `ForC` parts;
- declaration roots.

`AST::extra(at, count)` returns a non-owning `IndexList`. The list is valid only
while the AST is not mutated. Entries are interpreted according to the owning
node tag; the AST verifier checks range validity and required index kind.

## Declaration ranges

`DeclInfo` is the incremental and diagnostic boundary:

```cpp
struct DeclInfo {
    Node::NIndex node = Node::NNull;
    Node::NIndex node_begin = Node::NNull;
    Node::NIndex node_end = Node::NNull;   // exclusive
    Node::EIndex extra_begin = Node::ENull;
    Node::EIndex extra_end = Node::ENull;  // exclusive
    Node::TIndex first_token = Node::TNull;
    Node::TIndex last_token = Node::TNull;
    std::uint32_t start_offset = 0;
    std::uint32_t end_offset = 0;
};
```

Declarations are parsed contiguously. The parser records one `DeclInfo` per
top-level declaration. Incremental parsing can copy a declaration range without
walking the node tree, and CIR lowering can compute a declaration content key
directly from the byte range.

## Spans

Every node has a token range through `node_first_token` and `node_last_token`.
`AST::span(node)` converts it to a `SourceSpan` using the first and last token
offsets. For zero-width nodes (EOF recovery, synthesized nodes), the span is
explicitly marked empty.

Spans are byte-based and never include trailing trivia unless the node owns it.
A parent's span is the union of its children plus its delimiters. The AST
verifier checks containment for nodes that store delimiters or child lists.

## AST operations

- `addNode(tag, main_token, data, first_token, last_token)` appends a node and
  its span row.
- `addExtra(items)` appends a child list and returns its index.
- `setNodeData` / `setNodeRange` allow a parser to fill a node after children
  are parsed (for example a call with a trailing argument list).
- `parameters(fn)` and `returnType(fn)` decode the compact parameter encoding.
- `appendDeclaration(src, decl, token_delta, byte_delta)` deep-copies a
  declaration from another AST, rebasing all node, extra, and token indices.
- `validate()` checks structural invariants; `dump()` prints a debug tree.

Indices are 32-bit. The parser enforces a maximum node/extra/token count well
below 2^32, so index overflow is a diagnosed resource limit rather than a
wraparound bug.

## Serialization

Proposed `AstArtifact` stores columns, not pointers:

```text
header (magic, schema version, endianness, flags)
source bytes + digest
token columns (tags, starts, ends, flags, values, interned strings)
node columns (tags, main tokens, payload bytes)
extra-data column
span side tables
declaration ranges
parse errors
root index + file identity
```

Deserialization validates all ranges before constructing an `AST`. The artifact
digest is the SHA-256 of the canonical serialization, so two ASTs with the same
structure and source produce the same digest regardless of host path or
allocation order.

## Invariants

The AST verifier enforces:

1. `root` is a valid `Root` node or `NNull` for an empty file.
2. All node, token, and extra indices are in range or their documented null
   sentinel.
3. Node tag payloads use the correct union member; child lists are within
   `extra_data`; every referenced child is a valid node index.
4. Token ranges are ordered, within the token pool, and `first <= last`.
5. A declaration's node/extra/token/byte ranges are contiguous and consistent
   with the next declaration.
6. No two declarations claim the same token or byte range.
7. `main_token` is valid for the tag; synthesized nodes use `TNull` only where
   the parser explicitly allows it.
8. The source digest stored in the artifact matches the source bytes.
9. There are no dangling references after an incremental copy.

## Traversal and ownership

- The AST is an owned value. It can be moved but not copied accidentally;
  copying is explicit and used only by tests or whole-AST snapshots.
- Consumers never store `Node&` references across mutations.
- A `Node` is a value snapshot; use `AST::node(index)` to read one.
- Iteration over children is index-based through `IndexList`.
- The AST owns its source bytes. `std::string_view` token spellings point into
  the AST's source/token pool and are valid only while the AST lives.

## Files

| File | Role | Status |
| --- | --- | --- |
| `include/cora/AST/Node.h` | Node layout, tags, payload union | Present |
| `include/cora/AST/AST.h` | AST storage, DeclInfo, builder API | Present |
| `src/cora/AST/AST.cpp` | Node operations, dump, validation | Present |
| `include/cora/AST/AstArtifact.h` | Serialized AST | Proposed |
| `src/cora/AST/AstArtifact.cpp` | Serialization/deserialization | Proposed |
| `tests/Cora/Parser/AST.test.cpp` | Layout, extra-data, span tests | Present |
