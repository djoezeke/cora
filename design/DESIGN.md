## Features

### Builtin C-Interop

- import c headers in source.
- No b indgen, no IDL, no generated files.
- Bidirectional export.

### Visibility

- Everything is private by default.
- Modifier `pub`

### Zero-Cost Generics

### Function Overloading

### Custom-size ints and floats

### Custom memory layout

### Cross compilation

### Concurency & Parel

### Extreamely Fast Compilation

-

### Unified toolchain

## Goals

- Low-level memory access
- Manual & Predictale memory management
- Minimal, No mandatory runtime, no dependencies
- Direct hardware & OS interaction
- Static typing & Compile-time checking
- Unsafe/Controlled low-level operations
- Concurrency and atomic primitives
- Portability and ABI/toolchain support
- Deterministic resource control
- Goold tooling & seperate compilation
- Builtin C-interop with C and system ABIs

## Non-Goals

- No GC, no cycle collection
- No unsound UAF escape in safe code
- No external build sytem in the default path
- No mandatory runtime
- No implicit heap
- No c++ style ADL or textual template expansion
- Providing a builtin async runtime, task sheduler, or network stack
