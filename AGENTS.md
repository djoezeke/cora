## Compiler Architecture Rules

- **Dependency DAG (Strict):**
  `support` -> `syntax` -> `sema` -> (`codegen_c` | `codegen_llvm`) -> `apps/*`
  Never introduce circular dependencies or include `codegen_*` headers inside `syntax` or `sema`.
- **Tool Isolation:**
  - `lang_fmt` must ONLY link against `mylang::support` and `mylang::syntax`.
  - `lang_doc` must ONLY link against `mylang::support`, `mylang::syntax`, and `mylang::sema`.
- **LLVM Isolation:**
  Do not `#include <llvm/...>` in any public header under `include/mylang/`. Keep all LLVM headers confined to `src/libs/codegen_llvm/`.
- **Golden Tests:**
  When changing formatting rules, parser recovery, or C/LLVM code emission, update or add snapshot pairs in `tests/golden/` and run `ctest --test-dir build --output-on-failure`.
- **Diagnostics:**
  Never print errors directly to `std::cerr` inside library code; always emit structured diagnostics through `mylang::support::DiagnosticEngine` with exact `SourceSpan` ranges.

## Runtime & Standard Library Rules

- **ABI Stability (`runtime/`):** Keep `runtime/` strictly C11 (`extern "C"`). Never use C++ exceptions, RTTI, or STL inside `runtime/`.
- **Stdlib Purity (`stdlib/`):** Implement data structures (`Vec`, `Map`, `String`) in `stdlib/*.lang` on top of `ml_alloc`/`ml_realloc`/`ml_free` rather than hardcoding container logic in C or LLVM codegen.
- **Stdlib Testing:** Any change to `runtime/` or `stdlib/` must include an end-to-end execution test verifying identical output on both `--emit=c` and `--emit=llvm`.

## Target-Agnostic Runtime Rules

- **Zero Platform/Startup Code (`runtime/`):** Never add `main()`, `_start()`, assembly files (`.s`/`.S`), or OS-specific headers (`<stdio.h>`, `<stdlib.h>`, `<windows.h>`, `<unistd.h>`) to `runtime/`.
- **Freestanding Compilation:** `mylang_rt` must always compile cleanly with `-ffreestanding -fno-builtin`.
- **Hosted OS Bindings:** Place OS-specific bindings (`malloc`, file I/O, stdout) in `stdlib/std/*.lang` via `extern "C"` declarations, never inside `runtime/`.
