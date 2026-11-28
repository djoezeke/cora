---
description: "Use when editing Cora source examples, syntax fixtures, or language grammar and specification files."
applyTo:
  - "**/*.cora"
  - "design/**/*.ebnf"
---

# Cora Language and Grammar Rules

- Before changing syntax or semantics, inspect the current parser, AST, semantic
  analysis, and tests to establish what is implemented. A grammar or design
  proposal alone does not make a feature supported.
- Keep `design/grammer.cora` and the relevant language documentation aligned
  with implemented behavior when changing syntax. Preserve the existing
  filename; do not silently rename it.
- Test accepted and rejected forms, including useful diagnostic locations where
  applicable. Prefer small fixtures and focused parser/semantic tests over
  examples that rely on unsupported features.
- Keep examples consistent with the currently implemented compiler and clearly
  separate aspirational language design from executable examples.
