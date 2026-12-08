# The Cora Language

## Building

Cora is organized as linkable CMake components, each available from the
`Cora::` namespace (for example, `Cora::Lexer`, `Cora::CIR`, and
`Cora::Driver`). Consumers can add this repository with `add_subdirectory`
and link only the components they use, or install the exported targets and
load them with `find_package(Cora CONFIG)`.

```sh
cmake -S . -B build -DBUILD_TESTING=ON -DCORA_BUILD_BENCHMARKS=ON
cmake --build build --parallel
ctest --test-dir build --output-on-failure
ctest --test-dir build -L benchmark --output-on-failure
```

The component targets require C++20. Set `CORA_ENABLE_NATIVE_OPTIMIZATIONS=ON`
to enable host-specific CPU
optimizations; this option is ignored when cross-compiling. The target
architecture and platform are derived from CMake's target system variables.
Set `CORA_ENABLE_CLANG_TIDY=ON` to run clang-tidy as part of compilation.
