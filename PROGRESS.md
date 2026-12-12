# Cora Implementation Progress

Tracking the phases from `CACHE.md` §8.

## Phase 0 — Scaffolding & Build

- [x] CMake project builds all Cora component libraries and the `cora` executable.
- [x] Vendored BLAKE3 static library is linked into the cache component.
- [x] `CoraVersion.h` is generated at configure time with the git hash, build
      config, and BLAKE3 frontend version hash.
- [x] `cora --version` reports the build identity.
- [x] `cora --help` and the driver CLI options are available.
- [x] Catch2 tests are built and registered with CTest.
- [x] Build is warning-free under `-Wall -Wextra -Werror`.
- [x] `ctest --test-dir build --output-on-failure` passes.

## Current frontend focus

- [x] The frontend accepts the syntax in `examples/calc.cora` and
      `examples/main.cora`.
- [x] Qualified imports such as `import calc::add;` resolve the `calc` module
      and its selected symbol.
- [x] Typed declarations such as `sum : u32 = 0;` parse as bindings.
- [x] Functions, parameters, locals, expressions, calls, assignments,
      conditionals, loops, and returns lower to verified CIR.

## Remaining phases

- [ ] Phase 1 — Hash primitives
- [ ] Phase 2 — Manifest format
- [ ] Phase 3 — CasStore (durable, promotable)
- [ ] Phase 4 — CIR format
- [ ] Phase 5 — Lexer, AST, parser, AST-to-CIR
- [ ] Phase 6 — InterfaceCache and CacheKey
- [ ] Phase 7 — ModuleResolver (Tarjan) and Compilation
- [ ] Phase 8 — JobScheduler (parallel SCCs)
- [ ] Phase 9 — Garbage collection
- [ ] Phase 10 — Invalidation matrix
- [ ] Phase 11 — Documentation and CLI
