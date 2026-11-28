# Cora Repository Guide

Cora is a system programming language compiler implemented in C++17. Keep
changes focused, preserve existing behavior unless a change is intentional, and
do not overwrite unrelated working-tree edits.

## Repository map

- `include/Cora/` and `src/Cora/` contain public interfaces and compiler
  implementation, organized by compiler subsystem.
- `tests/Cora/` contains Catch2 tests organized by subsystem;
  `tests/fixtures/` contains language inputs used by tests.
- `tools/cora/` contains the `cora` command-line executable.
- `design/` and `docs/` contain language and architecture material. Treat
  design documents as proposals unless the implementation and tests confirm a
  feature is supported.

Trace the current implementation before changing a compiler phase. Do not
assume every stage described in design documents is implemented or wired into
the executable.

## Configure, build, and test

From the repository root, configure a Ninja build with tests and a compilation
database:

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DCMAKE_EXPORT_COMPILE_COMMANDS=ON
cmake --build build --parallel
ctest --test-dir build --output-on-failure
```

Catch2 is found by CMake or fetched with `FetchContent` when needed. For an
existing build directory, keep its configured generator and compiler; use a
separate build directory when changing toolchains.

Format changed C++ files with the repository `.clang-format` configuration.
Run `clang-tidy -p build` on changed C++ implementation files when the
compilation database is available. The repository `.clang-tidy` treats enabled
warnings as errors; distinguish new findings from pre-existing ones.

## Change expectations

- Follow the C++17 requirement and the checked-in clang-format/clang-tidy
  configuration; see the matching instructions under `.github/instructions/`.
- For language changes, update the relevant design/grammar material, compiler
  implementation, regression tests, and user-facing documentation as applicable.
- Add or update tests at the narrowest affected compiler layer and run the
  relevant test target(s), then the full CTest suite when practical.
- Inspect `git status` and the diff before finishing. Do not stage, revert, or
  modify unrelated user changes or generated build/dependency files.