---
description: "Use when changing C++ compiler, tests, or CLI code. Covers Cora's C++17 baseline, naming, formatting, diagnostics, and ownership conventions."
applyTo:
  - "include/Cora/**/*.h"
  - "src/**/*.cpp"
  - "tests/**/*.cpp"
  - "tools/**/*.cpp"
---

# C++ Change Rules

- Keep code compatible with the project's required C++17 standard. Prefer
  standard-library facilities and existing project helpers over new
  dependencies.
- Follow `.clang-format` and `.clang-tidy`; the configured naming checks use
  lowercase identifiers and `m_` for private members. Do not reformat
  unrelated code.
- Use RAII and explicit ownership. Avoid introducing owning raw pointers,
  unchecked indexing, or lifetime assumptions in compiler data structures.
- Preserve existing diagnostic IDs, source spans, and error-recovery behavior
  when changing lexing or parsing. Add regression tests for changed behavior.
- Keep subsystem interfaces in `include/Cora/` and their implementations in
  the corresponding `src/Cora/` directory. Add tests under the matching
  `tests/Cora/` subsystem.
- Build and test using the commands in the root `AGENTS.md`; run clang-format
  and clang-tidy on changed files when available.
