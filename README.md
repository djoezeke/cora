# cora
The Cora Language 

## Compiler pipeline

The compiler lowers a source file through lexer tokens, AST, CIR, semantic
analysis, AIR, and the portable C backend. The semantic stage performs name
resolution, type checking, basic ownership/borrow checks, comptime integer
evaluation, and generic-instance discovery.

Build and inspect a source file:

```text
cora --emit stats source.cora
cora --emit check source.cora
cora --emit c -o source.c source.cora
cora --emit-header -o source.c source.cora
cora --emit llvm-ir -o source.ll source.cora
cora fmt source.cora
cora vet examples/pro
```

When `-o` is omitted, `cora --emit c source.cora` writes the generated output
next to the input as `source.c`. The same naming rule applies to textual LLVM
IR (`source.ll`) and the other dump formats.
`--emit-header` additionally writes `source.h`; it contains the generated
types and declarations, uses C linkage when included from C++, and can be
included by C or C++ compilers. The generated C remains self-contained and
preserves source locations with `#line` directives.

A project can be built or checked by pointing the driver at its directory or
`cora.toml` manifest:

```text
cora build examples/pro
cora check examples/pro
cora --emit c --emit llvm-ir examples/pro
```

## Core and hosted libraries

The Cora-authored libraries are under `lib/`. `lib/corelib/` contains
platform-independent helpers; `lib/std/` provides hosted console and
byte-oriented file I/O using the hosted C ABI. Import them from a project with
`import "corelib/core";`, `import "std/io";`, and `import "std/file";`.
The project driver searches the project and its parent `lib/` directories for
library modules.

An import may select names from a module using a quoted `::{...}` suffix:

```cora
import "corelib::core::{min_u32, max_u32}";
```

The compiler loads the module and checks each selected name before lowering.

`cora fmt` formats source files in place; use `--check` to check without
writing, or `--stdout` to print formatted contents. `cora vet` parses and
analyzes source modules through CIR and borrow checking without running code
generation. The driver invokes the sibling standalone `cora-fmt` and
`cora-vet` executables for these subcommands. The tools can also be run
directly as `cora-fmt` and `cora-vet`.
The simple formatter normalizes indentation and trailing whitespace.
`cora fmt --check` reports a source diagnostic with a replacement suggestion
for files that need formatting.
Formatter settings can be placed in `[tool.fmt]` in `cora.toml`, or directly
in `corafmt.toml`; supported keys are `indent_width` (1-16) and `use_tabs`.
Vet settings can be placed in `[tool.vet]` or `coravet.toml`; `verbose` prints
a successful analysis summary and `cache` (default `true`) enables successful
analysis caching under `.cora-cache/vet/`. Source files and transitively
imported modules are still parsed to calculate the cache key; cache hits skip
CIR lowering and analysis. Use `--no-cache` to disable the cache. Both
standalone config filenames are searched alongside `cora.toml` from the
source/project directory upward, and `--config` selects a specific file.

The driver parses the manifest with `mytoml`, resolves the entry point from
`[project]`/`[package]` metadata (falling back to `src/main.cora`), and loads
imported modules lazily. The command-line surface is parsed with `argparse`.

Generic parameters are represented by their portable C erased form (`int64_t`
for unconstrained values), while generic type aliases are emitted as C
typedefs. The generated C source uses only standard C headers and can be
compiled by a conforming C compiler. The LLVM IR backend emits portable
textual IR directly from the SSA CFG AIR and requires no LLVM library at
compiler build time.

## Testing, benchmarks, and fuzzing

`cora test` discovers tests from the AST at build time. Files under `test/` or
`tests/`, and any `*_test.cora` file, contain test modules; standalone benchmark
sources live in `benches/`. Functions named `test` or `test_*` are tests; `bench`, `bench_*`, `test_bench`, or
`test_bench_*` are micro-benchmarks; `fuzz`, `fuzz_*`, `test_fuzz`, or
`test_fuzz_*` are fuzz targets. The reference project is
`examples/pro/test/calc.cora`.

```text
cora test examples/pro
cora test examples/pro --list
cora test examples/pro --filter 'calc \[add\]' --tag integration
cora test examples/pro --no-run
cora test examples/pro --bench
cora test examples/pro --fuzz test_fuzz --fuzztime 30s
```

Every discovered entry is lowered to a target-independent CIR wrapper with the
fixed C ABI `uint32_t cora_test_<id>(void)`. C, LLVM, WebAssembly, and custom
backends emit the same symbols and descriptor layout, so the built-in runtime
does not depend on the backend. Normal `cora test` runs fuzz seed corpora as
regression tests; mutation and coverage-guided fuzzing only run with `--fuzz`.
See [`design/testing.md`](design/testing.md) for the full design.

## Design documentation

The language, compiler pipeline, toolchain, and repository layout are specified
in [`design/`](design/README.md). Start with:

- [`design/DESIGN.md`](design/DESIGN.md) -- language overview and goals.
- [`design/pipeline.md`](design/pipeline.md) -- the canonical S00-S14 stages.
- [`design/toolchain.md`](design/toolchain.md) -- driver, manifest, build
  scripts, tests, benchmarks, and package management.
- [`design/structure.md`](design/structure.md) -- repository and project layout,
  builtins, and the `.cora-cache`/`.cora-build` contract.
