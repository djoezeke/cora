You are tasked with refactoring and standardizing this C++ codebase to strictly follow the **Google C++ Style Guide** (with specific custom naming prefixes), integrating `clang-format` and `clang-tidy` into CMake, and adding a CI workflow to enforce compliance on every push and pull request.

### 1. Naming Conventions & Refactoring Rules
Refactor all existing symbols across `src/`, `include/`, and `tests/` to match the following rules (updating all references, call sites, and headers cleanly without breaking builds):
- **Namespaces:** `lower_case` (e.g., `namespace my_project`). Avoid `using namespace` in headers or global scope.
- **Types (Classes, Structs, Enums, Type Aliases):** `CamelCase` (e.g., `class SyntaxTree`, `struct TokenSpan`).
- **Functions & Methods:**
  - Regular functions and non-trivial methods: `CamelCase` (e.g., `ParseExpression()`, `ComputeHash()`).
  - Cheap, inline accessors/mutators: `lower_case` matching the field name without prefix (e.g., `token_count()`, `set_token_count()`).
- **Variables:**
  - Local variables and function parameters: `lower_case` (e.g., `token_index`, `source_buffer`).
  - Private & protected class/struct member variables: `m_` prefix + `lower_case` (e.g., `m_token_count`, `m_source_text`). *(Note: Public struct fields omit `m_` and use plain `lower_case`.)*
  - Constants (`constexpr`, `const` globals/static locals) & Enumerators: `c_` prefix + `lower_case` or `kCamelCase`—use **`c_` prefix + `lower_case`** consistently (e.g., `constexpr int c_max_depth = 64;`, `enum class Kind { c_identifier, c_literal };`).
  - Global / static storage variables (non-const): `g_` or `s_` prefix + `lower_case` (e.g., `g_logger`, `s_instance_count`).
- **Macros & Header Guards:** `UPPER_CASE_WITH_UNDERSCORES`. Ensure all headers have `#ifndef PROJECT_PATH_FILE_H_` guards matching the file path.

### 2. Google C++ Idioms & Formatting
- **Formatting:** Left-align pointers and references (`int* ptr`, `const std::string& ref`), 2-space indentation, 80-column line limit, and braces on all control flow statements (`if`, `for`, `while`).
- **Idioms:**
  - Mark single-argument constructors `explicit`.
  - Use `nullptr` instead of `NULL` or `0`.
  - Use `override` on all overridden virtual methods.
  - Prefer C++ casts (`static_cast`, `reinterpret_cast`) over C-style casts.
  - Pass output parameters by pointer (`*out`) rather than non-const reference where mutation occurs.

### 3. Configuration Files to Create
Create the following configuration files in the repository root:

1. **`.clang-format`**:
   - Base on `BasedOnStyle: Google`.
   - Enforce `PointerAlignment: Left`, `IndentWidth: 2`, `ColumnLimit: 80`, and `SortIncludes: CaseSensitive`.

2. **`.clang-tidy`**:
   - Enable `google-*`, `bugprone-*`, `modernize-*`, `performance-*`, and `readability-identifier-naming` (disabling conflicting checks like `google-runtime-int` only if fixed-width integers are already used).
   - Configure `readability-identifier-naming` `CheckOptions` to strictly enforce every naming rule in Section 1 (`PrivateMemberPrefix: m_`, `ProtectedMemberPrefix: m_`, `ConstantPrefix: c_`, `EnumConstantPrefix: c_`, `GlobalVariablePrefix: g_`, `StaticVariablePrefix: s_`, `VariableCase: lower_case`, `ParameterCase: lower_case`, `ClassCase: CamelCase`, `StructCase: CamelCase`, `FunctionCase: CamelCase`, `MethodCase: CamelCase`).
   - Set `WarningsAsErrors: '*'`.

### 4. CMake Integration (`CMakeLists.txt`)
Update `CMakeLists.txt` so that:
- `CMAKE_EXPORT_COMPILE_COMMANDS` is forced `ON`.
- An option `ENABLE_CLANG_TIDY` (default `OFF` for fast local iteration, `ON` in CI) sets `CMAKE_CXX_CLANG_TIDY` when enabled.
- Custom targets `format` (runs `clang-format -i` on all project `.cpp`/`.hpp`/`.h` files) and `format-check` (runs `clang-format --dry-run --Werror`) are available via `cmake --build build --target format`.

### 5. CI Workflow (`.github/workflows/lint.yml`)
Create a GitHub Actions workflow triggered on `push` and `pull_request` that:
1. Installs `clang-format` and `clang-tidy`.
2. Runs `clang-format --dry-run --Werror` across all project source and header files.
3. Configures CMake with `-DCMAKE_EXPORT_COMPILE_COMMANDS=ON` and runs `run-clang-tidy -p build -header-filter='^(src|include)/.*'` so any formatting or naming violation fails the build.

### 6. Execution & Verification Steps
1. Create `.clang-format`, `.clang-tidy`, the CMake targets, and `.github/workflows/lint.yml`.
2. Rename symbols systematically across the codebase (use `clang-tidy --fix` where safe, followed by manual/AST-aware renaming so public/private members, constants, and call sites stay 100% consistent).
3. Run `clang-format -i` on all modified files.
4. Build the project and run all existing tests to verify zero regressions.
5. Run `clang-format --dry-run --Werror` and `run-clang-tidy` locally to confirm zero warnings or errors remain.
