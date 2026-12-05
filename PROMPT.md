Design

Token Representation:

```c++
struct Token {
    Tag tag; // The type of the token
    Loc loc; // start and end positions
};
```

Lexer Implementation:

```c++
class Lexer {
public:
  Lexer(std::uint32_t fileId, SourceManager &sm, Config config);
}
```

Ast Representation:

```c++
struct Ast {
    std::vector<std::unique_ptr<AstNode>> nodes;
};
```

CIR : Data-Oriented (SoA)

- file-level incremental caching and lazy compilation.
- name resolution and type inference.
- cacheable and reusable.

AIR : flat , SSA-like that represents cora functions as a Control Flow Graph (CFG) of basic blocks and instructions.

- fully typed and monomorphized.
- must preserve cora semantics.
- for borrow checking and ownership semantics.
- for cora specific optimizations
- for compile-time execution.
