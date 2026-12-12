You are implementing Phase 0 of the Cora compiler cache.

Read `CACHE.md` (v0.1.0) fully before starting.

Your task is Phase 0: Scaffolding & Build.

Prerequisites:

- None (this is the initial scaffolding phase).
- Inspect the existing repository layout (`CMakeLists.txt`, `.github/workflows/`, `.gitignore`, `deps/`, `include/Cora/`, `src/`, `tests/`, `tools/`) so your additions integrate cleanly without clobbering existing project configuration.

Deliverables (from §8, Phase 0):

1. Vendor the official BLAKE3 C + SIMD assembly implementation (`BLAKE3/c`) into `deps/blake3/` (`blake3.h`, `blake3.c`, `blake3_dispatch.c`, `blake3_portable.c`, `blake3_neon.c`, and `blake3_*_x86-64_*.{S,asm}`).
   - Build it as a static CMake library `cora_blake3` with SIMD enabled, single-threaded (no TBB dependency), and third-party compiler warnings suppressed (`-w` on GCC/Clang, `/W0` on MSVC).
2. Configure `CMakeLists.txt` (C++20, `-Wall -Wextra -Werror` on all Cora targets) to build:
   - `cora_blake3` (static library)
   - `libcora_cache` (links `cora_blake3`)
   - `libcora_driver` (links `libcora_cache`)
   - `cora` executable (`tools/cora/main.cpp`, links `libcora_driver`)
   - Test executables registered with CTest (`enable_testing()`).
3. Create `CoraVersion.h.in` and configure CMake to generate `CoraVersion.h` at configure time:
   - Capture the current git commit hash (fallback to `SOURCE_DATE_EPOCH` or `"unknown"` if `.git` is unavailable) and `CMAKE_BUILD_TYPE`.
   - Compute `CORA_FRONTEND_VERSION_HASH` as the 64-char lowercase hex BLAKE3 derived-key hash (`context = "cora-frontend-v1"`) over the git hash and build config (you may compile/run a tiny configure-time helper or CMake script using `deps/blake3/`).
   - Substitute `@CORA_GIT_HASH@`, `@CORA_BUILD_CONFIG@`, and `@CORA_FRONTEND_VERSION_HASH@` into `CoraVersion.h`.
4. Implement minimal `tools/cora/main.cpp` supporting `--version` (prints `CORA_FRONTEND_VERSION_HASH`, git hash, and build config) and `--help`.
5. Create the full directory tree and placeholder source/header files per §7 (`include/Cora/...`, `src/...`, `tests/unit/...`, `tests/cache_conformance/...`), with `#pragma once` in headers and `// TODO: Phase N` stubs in `.cpp` files so all targets compile cleanly with zero warnings.
6. Populate `tests/fixtures/` with the five fixture sets from §8 Phase 0:
   - `single_fn/main.cora`
   - `two_files/main.cora`, `two_files/calc.cora`
   - `private_change/main.cora`, `private_change/calc.cora`
   - `diamond/a.cora`, `diamond/b.cora`, `diamond/c.cora`, `diamond/d.cora`
   - `cyclic/a.cora`, `cyclic/b.cora`
7. Update `.gitignore` to ignore `.cora-cache/` and `build/`.
8. Update CI workflow (`.github/workflows/`) to configure with CMake, build, and run `ctest --output-on-failure`.
9. Create `PROGRESS.md` with a checklist tracking Phases 0–11, marking Phase 0 complete once all acceptance checks pass.

Acceptance Criteria:

- `cmake -B build && cmake --build build` succeeds with zero warnings under `-Wall -Wextra -Werror`.
- `ctest --test-dir build --output-on-failure` succeeds (including a smoke test verifying `cora --version`).
- `./build/tools/cora/cora --version` prints the 64-char `frontend_version_hash`, git hash, and build config.

Rules:

- Do Not change directory structure or file names from currrent layout.
- Do NOT pre-implement logic from Phases 1–11 (keep stub `.cpp` files minimal).
- Do NOT add external dependencies beyond C++20 stdlib and vendored `BLAKE3/c`.
- Run all acceptance tests before declaring done. Fix the implementation, not the tests.
- If anything is ambiguous, prefer interpretations consistent with §1.2 (Key Design Decisions).

Report:

1. Files created/modified.
2. Acceptance tests: pass/fail per check with command outputs.
3. Deviations from the plan (if any) and why.
4. Updated `PROGRESS.md` content.
