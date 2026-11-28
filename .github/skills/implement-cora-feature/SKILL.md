---
name: implement-cora-feature
description: "Implement or extend a Cora language or compiler feature across grammar, compiler phases, diagnostics, tests, and documentation. Use for syntax, type-system, ownership, semantic-analysis, IR, or code-generation changes."
argument-hint: "Describe the Cora feature and expected behavior"
---

# Implement a Cora Feature

Use this workflow for end-to-end compiler changes. Start with the requested
behavior and establish the implementation's current limits before editing.

## Procedure

1. Read the relevant material in `design/`, `docs/`, and
   `design/grammer.cora`. Confirm which parts are implemented by tracing code
   and tests; do not treat proposals as shipped behavior.
2. Trace the smallest relevant path through `include/Cora/`, `src/Cora/`, and
   `tools/cora/`. Identify phase boundaries and existing diagnostic and error
   recovery patterns.
3. Define observable behavior, including valid inputs, invalid inputs, and
   diagnostics or source locations that should result.
4. Implement the feature in the existing subsystem structure. Update public
   interfaces only when needed; preserve existing behavior outside the change.
5. Add focused regression tests in `tests/Cora/` and update relevant Cora
   fixtures, grammar, and user documentation.
6. Configure/build/test using the root `AGENTS.md` commands. Run the
   subsystem's tests first, then the full CTest suite when practical. Format
   and run clang-tidy on changed C++ files when available.
7. Review the diff for incomplete phase wiring, unrelated changes, and
   unsupported claims in examples or docs.

## Completion report

State the implemented behavior, compiler phases touched, regression coverage,
commands run and their outcomes, and any known unsupported cases.
