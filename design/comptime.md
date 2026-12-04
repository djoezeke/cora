# Compile-time evaluation

> Status: **Partial**. `cora::sema::ComptimeEvaluator` evaluates a small integer
> subset of CIR. The value model, fuel accounting, const generics, target-aware
> layouts, and cache artifacts are target design.

Compile-time evaluation is a deterministic interpreter over a restricted,
typed subset of the language. It supplies constants to the parser, type system,
layout engine, monomorphizer, C importer, and attribute processor. It is not a
general-purpose host execution environment.

## What is evaluated at compile time

| Context | Example | Result |
| --- | --- | --- |
| Array length | `[u8; 4 * 1024]` | `usize` constant |
| Const item | `const N: usize = 1 << 12;` | typed value |
| Const generic argument | `FixedBuffer<T, 16>` | monomorphization key |
| `cfg` predicate | `cfg(target_os = "linux")` | boolean |
| Attribute argument | `[[align(64)]]` | integer |
| Enum discriminant | `enum E { A = 1, B = A + 4 }` | integer |
| C macro constant | `#define BUFSIZ 8192` | imported constant |
| Static initializer | `static TABLE: [u8; 4] = ...` | byte image |
| Compile-time function | `comptime { ... }` | value or error |

## Value model

```cpp
enum class ConstKind : std::uint8_t {
    Void, Bool, Int, Float, Char,
    String, Bytes, Array, Struct, Union, Enum,
    Pointer, Function, Type, Null
};

struct ConstValue {
    ConstKind kind = ConstKind::Void;
    sema::Type::Id type = 0;
    std::variant<
        std::monostate,
        bool,
        std::int64_t,
        std::uint64_t,
        double,
        std::string,
        std::vector<ConstValue>
    > data;
    core::Digest digest; // canonical content digest for caching
};
```

Integers are represented with an explicit width and signedness. A value that
does not fit its declared type is a diagnostic, not a silent truncation. Floats
with custom widths are evaluated in a deterministic software format when the
host format cannot represent them exactly.

Pointers and references may appear only as opaque compile-time identities. The
evaluator never dereferences a host address. Compile-time allocation uses a
bounded arena; the resulting value is materialized as bytes by the layout
engine, not as a host pointer.

## Evaluator

```cpp
class ComptimeEvaluator final {
public:
    ComptimeResult evaluate(const EvalRequest &request);
    // Existing narrow API: evaluate a CIR body/instruction to int64.
    std::optional<std::int64_t> evaluate(
        const cir::CIR &module, cir::BIndex body, cir::IIndex instruction) const;
};

struct EvalRequest {
    const cir::CIR *cir;
    const sema::SemanticUnit *unit;
    DefId function;                 // comptime function, if any
    std::vector<ConstValue> args;
    const TargetDescriptor *target;
    EvalLimits limits;
    core::Digest environment_digest;
};

struct EvalLimits {
    std::uint64_t steps = 1'000'000;
    std::uint64_t memory_bytes = 64ull * 1024 * 1024;
    std::uint32_t call_depth = 256;
    std::uint32_t loop_iterations = 1'000'000;
};
```

Execution is an explicit interpreter over typed AIR or a dedicated const-IR
subset. It uses an explicit call stack and an explicit value stack, so host
stack overflow is impossible. Recursion and loops consume fuel.

Evaluation rules:

- Evaluation is deterministic for the same inputs and limits.
- Integer overflow follows the language's defined compile-time semantics and is
  diagnosed in safe contexts.
- Division by zero, out-of-bounds indexing, invalid union access, and invalid
  pointer casts are compile-time errors.
- No file, network, clock, environment, or process access is available unless a
  future `comptime` capability is explicitly granted and recorded in the cache
  key.
- Panics in comptime are diagnostics that include the evaluation backtrace.

## Fuel and resource control

Every operation consumes a deterministic unit of fuel. Fuel is not wall-clock
time. Exhaustion produces `err_comptime_limit` with the operation kind, the
call stack, and the configured limit. The limit configuration is part of the
cache key; changing it cannot reuse an artifact that exhausted a smaller limit.

Memory accounting covers the value arena, string/byte buffers, and evaluated
aggregate values. `const` items that exceed the memory limit fail the unit.

## Queries and memoization

Comptime evaluation is query-driven:

```text
ConstQuery = (function or const body, argument values,
              target data model, evaluator version, limits)
```

The query engine memoizes results in memory and the CAS stores a
`ConstArtifact`:

```cpp
struct ConstArtifact {
    core::Digest key;
    ConstValue value;
    core::Digest value_digest;
    std::vector<Diagnostic> diagnostics;
    bool succeeded = false;
};
```

Queries are deduplicated across declarations, generic instances, and targets
when the data model matches. A cycle in const evaluation is an error that names
the cycle.

## Integration points

### Layout

`LayoutEngine` asks the evaluator for array lengths, struct field counts,
alignment arguments, enum discriminants, and const generic parameters. Layout
results are target-specific and are not memoized across targets with different
data models.

### Monomorphization

Const generic arguments are evaluated values, not source text. Two instances
with the same canonical value digest are the same instance. An unevaluated
const expression blocks instantiation and is reported at the source span.

### C interop

C macros that expand to integer, float, string, or byte-sequence constants are
evaluated by the C importer and exposed as Cora constants. Function-like macros
are imported only when the importer can prove a safe, typed expansion; otherwise
they remain unavailable with a diagnostic that names the macro.

### Attributes and `cfg`

`cfg` evaluation must not depend on the host. It receives a `CfgContext` built
from the target descriptor, features, profile, and environment values explicitly
declared in the manifest. Any environment variable used by `cfg` is recorded in
the build manifest and cache key.

## Determinism

- No host pointer values, hash map iteration order, or locale-dependent
  formatting may appear in a value.
- Floating-point evaluation uses a documented rounding mode and target format;
  it does not depend on the host's `long double`.
- String and byte values are canonical sequences, not interned host addresses.
- `ConstValue::digest` is computed from a canonical typed encoding, so equal
  values across runs have equal digests.

## Diagnostics

Representative codes:

| Code | Meaning |
| --- | --- |
| `err_comptime_limit` | Step/memory/depth/iteration budget exhausted |
| `err_comptime_cycle` | Recursive const query cycle |
| `err_comptime_overflow` | Integer/float constant overflow |
| `err_comptime_div_zero` | Division or remainder by zero |
| `err_comptime_oob` | Compile-time array/index out of bounds |
| `err_comptime_unsafe` | Forbidden operation in a const context |
| `err_comptime_not_const` | Expression is not evaluable |
| `err_comptime_type` | Value/type mismatch during evaluation |

Every diagnostic includes the evaluation call stack when one exists.

## Events

- `comptime.started` -- query key and limits digest.
- `comptime.completed` -- value digest, steps, memory.
- `comptime.failed` -- first diagnostic code and limit state.
- `comptime.hit` -- cached value restored.

## Files

| File | Role | Status |
| --- | --- | --- |
| `include/cora/Sema/ComptimeEvaluator.h` | Evaluator API | Present |
| `src/cora/Sema/ComptimeEvaluator.cpp` | Evaluator implementation | Present |
| `include/cora/Sema/ConstValue.h` | Value/result model | Proposed |
| `include/cora/Sema/ConstArtifact.h` | Cache artifact | Proposed |
| `src/cora/Sema/ConstValue.cpp` | Canonical encoding/digest | Proposed |
| `tests/Cora/Sema/Comptime.test.cpp` | Evaluator tests | Proposed |
