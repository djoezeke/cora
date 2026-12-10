Audit and add comprehensive Doxygen documentation (`/** ... */` and `///<` using `@tag` syntax) across the C++ files in this project (target scope: `$ARGUMENTS`).

### Phase 1: Reference Style Alignment
Before writing any documentation, inspect the project's existing documentation conventions to ensure 100% stylistic consistency:
1. **Check Reference Sources:** Look at mytoml documentation in deps folder for existing Doxygen conventions and documentation patterns.
2. **Match Conventions:** Extract and strictly mirror the reference style's:
   - **Comment delimiters:** e.g., `/** ... */` vs `///` blocks, and inline `///<` vs `/**< ... */`.
   - **Voice & phrasing:** e.g., third-person indicative ("Returns the...") vs imperative ("Return the..."), sentence length, and capitalization.
   - **Tag ordering & alignment:** e.g., vertical alignment of `@param` descriptions, blank lines between `@brief` and `@param`, and preferred cross-reference syntax (`@see`, `@ref`, or backticks).
   - **Section grouping:** e.g., `@defgroup`, `@addtogroup`, or `@{ ... @}` member groups if used in the reference.
3. If no reference style exists in the workspace, default to the standard `@tag` rules below.

### Phase 2: Workflow
1. **Discover Files:** Use `Glob` to find all `.h`, `.hpp`, `.hxx`, and `.cpp` files in the target scope (exclude `build/`, `third_party/`, and external dependencies).
2. **Process in Batches:** Document 3–5 files at a time, starting with public headers before `.cpp` implementation files.
3. **Edit In-Place:** Use the `Edit` tool to insert documentation without disrupting surrounding code.
4. **Verify:** Run the build or `doxygen` (if configured) via `Bash` to confirm zero compilation errors and zero Doxygen warnings.

### Strict Rules
- **Zero Logic Changes:** Do NOT modify any C++ code, signatures, preprocessor directives, includes, or existing code formatting. Only insert or update documentation comments.
- **No Duplicate Docblocks:** Put full API documentation on declarations in header files (`.h`/`.hpp`). In `.cpp` files, only document `@file` headers, static/internal helpers, and anonymous namespace items—never duplicate full docblocks on out-of-line definitions.
- **Concrete & Factual:** Base every description strictly on actual implementation details (ownership, lifetimes, pointer nullability, error returns, invariants). Avoid generic filler like "Constructor for X" or "Gets Y".

### Doxygen `@tag` Coverage Requirements
Document every symbol using `@` tags (adapted to match Phase 1's reference style):

- **Files:** Top-of-file block with `@file <filename>` and `@brief` explaining the file's architectural role.
- **Namespaces:** `@brief` comment above namespace declarations explaining the module's responsibility.
- **Structs, Classes, & Unions:**
  - `@brief` summary + detailed notes on invariants, memory ownership, and thread-safety.
  - Trailing `///<` comment on **every** member field explaining its purpose, units, or valid range.
- **Enums & `enum class`:**
  - `@brief` explaining what the enum represents.
  - Trailing `///<` comment on **every** enumerator value.
- **Functions, Methods, & Constructors:**
  - `@brief` (single concise sentence).
  - Detailed paragraph if control flow, state mutation, or complexity is non-trivial.
  - `@tparam` for every template parameter and concept constraint.
  - `@param[in]`, `@param[out]`, or `@param[in,out]` for every parameter.
  - `@return` for all non-`void` functions (explicitly document error states, `std::optional`, `std::expected`, or sentinel values).
  - `@throws`, `@pre`, `@post`, or `@note` for exceptions, `noexcept` contracts, preconditions, and side effects.
- **Type Aliases, Concepts, Constants, & Macros:** `@brief` (plus `@param` for function-like macros and `@tparam` for concepts).
