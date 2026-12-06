# Built-in testing, benchmarking, and fuzzing

> Status: **Proposed**. This document defines the target design for the built-in
> `cora test`, `cora bench`, and fuzz workflows. The discovery, CIR test ABI,
> harness, and runners are not wired into the driver yet. The reference user
> API is [`examples/pro/test/calc.cora`](../examples/pro/test/calc.cora); it
> defines the public API names and shape, while this document defines the
> binding semantics behind them.

Cora ships its test framework with the compiler. A project does not add a test
dependency, write a registration function, or generate bindings. Test functions
are ordinary Cora functions found in the AST, lowered to a target-independent
CIR test representation, and exported through one fixed C ABI. The runtime that
executes them never knows which backend produced the object file.

## Goals

- **Go-style discovery.** A function named `test`, `test_*`, `bench`,
  `bench_*`, `fuzz`, or `fuzz_*` in a test source file is a test-like entry,
  including the compound `test_bench*` and `test_fuzz*` spellings. No proc macro,
  attribute, or manual registry is required.
- **Unit and integration testing.** `*_test.cora` files beside the code are
  unit-test modules; files under `test/` (and the compatible `tests/` spelling)
  are integration-test modules.
- **One ABI for every backend.** CIR owns the test symbol, signature, metadata,
  and wrapper body. LLVM, C, WebAssembly, and custom backends emit the same
  C-ABI symbols and the same table layout from that CIR.
- **Deterministic selection.** Name filters, tags, skip rules, sharding, and
  listing are evaluated in a stable order. Discovery never depends on file
  system iteration order.
- **Benchmarks and fuzzing are part of the same model.** They are discovered,
  filtered, tagged, compiled, and reported like tests, but they run in distinct
  profiles and never run during an ordinary test pass by accident.
- **Cross compilation is explicit.** A test binary for another target requires a
  configured runner or emulator. The driver never falls back to host execution.

## Non-goals

- Replacing the build system or compiling with a second compiler.
- Caching test execution by default. Tests may have side effects.
- Making `cora test` depend on a host C compiler when the selected backend is
  not the C backend.
- Running benchmarks or the fuzz mutator as part of a normal `cora test`.
- Requiring a test framework in the dependency graph.

## User model

### Discovery roots

The test planner classifies every source file reachable from the package or an
explicit path:

| Source | Classification | Default suite |
| --- | --- | --- |
| `<package>/test/**/*.cora` | Integration test module | One target per file |
| `<package>/tests/**/*.cora` | Integration test module (compatibility alias) | One target per file |
| Any other `*_test.cora` under `src/` or the package root | Unit test module | One target per package |
| `src/**/*.cora` without a test suffix | Production module | Included in its unit suite with `cfg(test)` true |
| `benches/**/*.cora` | Standalone benchmark module | One target per file or grouped by manifest |
| `testdata/`, `fixtures/`, hidden directories, `.cora-cache/`, `.cora-build/`, `vendor/` | Not source | Fixtures only |

An explicit `[[test]]`, `[[bench]]`, or `[[fuzz]]` entry overrides the
conventional root. `harness = "none"` disables generated discovery and uses the
listed files as a freestanding target.

The reference file is therefore discovered without configuration:

```text
examples/pro/test/calc.cora  ->  integration test target "calc"
```

`cfg(test)` is true while compiling test modules and their unit-suite
dependencies. It is false for production builds. The value is part of the CIR
cache key, so a production CIR is never reused as a test CIR.

### Which functions become test entries

Only top-level function declarations are considered. Nested functions, methods,
generic functions, variadic functions, and `extern` declarations are rejected
with a diagnostic when they use a test name. Attributes and names refine entries
inside a test source; they do not reclassify a production file. A function in
`src/` becomes test-discoverable only when its file is a `*_test.cora` module or
the file is explicitly listed by a test target.

Kind selection is ordered; the first matching rule wins:

| Rule | Kind | Meaning |
| --- | --- | --- |
| Explicit `[[test]]`, `[[bench]]`, or `[[fuzz]]` attribute | Attribute | Overrides the name |
| Name is `bench`, starts with `bench_`, or starts with `test_bench` | Benchmark | Micro-benchmark |
| Name is `fuzz`, starts with `fuzz_`, or starts with `test_fuzz` | Fuzz target | Seed corpus and fuzzing |
| Name is `test` or starts with `test_` | Test | Ordinary test case |

The rules are ordered, so `test_bench_sort` is a benchmark and `test_fuzz_url`
is a fuzz target; neither falls through to the `test_` rule. The longest
reserved prefix is removed only for the human display name. The canonical
identity always uses the source function name unchanged, so `test_bench` and
`test_bench_sort` cannot collide.

Accepted source signatures are:

```cora
// Tests
func test(t: *test::T) -> void
func test_parse() -> void
func test_parse() -> bool              // true = pass
func test_parse() -> u32               // 0 = pass, non-zero = fail

// Benchmarks
func test_bench(b: *test::B) -> void
func bench_sort() -> void
func bench_sort(b: *test::B) -> void

// Fuzz targets
func test_fuzz(f: *test::F) -> void
func fuzz_parse_url(f: *test::F) -> void
```

A context parameter is optional for tests and benchmarks. When present, it must
be exactly `*test::T`, `*test::B`, or `*test::F` matching the kind. A fuzz target
always receives `*test::F`. Generic parameters, return types other than the
forms above, and more than one parameter are errors. Visibility is irrelevant:
the compiler may call a private test function because it generates the wrapper
in the same CIR module.

### Reference API

`std::test` is the public Cora module. It is a thin, `[[repr(C)]]` facade over the
builtin runtime in `builtin/test/`; its source lives with the toolchain standard
library under `lib/cora/test/`. It is a builtin module, so a project cannot
shadow it with a dependency.

```cora
import "std::test::{T, B, F}";

pub func test(t: *test::T) -> void {
    t->section("calc [add]", []() {
        t->require(calc::add(3, 2) == 5);
        t->require(calc::add(2, 3) == 5);
    });
}

pub func test_bench(b: *test::B) -> void {
    let data := generateRandomSlice(10_000);
    b.ReportAllocs();
    b.ResetTimer();

    for (i := 0; i < b.N; i++) {
        b.StopTimer();
        let tmp := slices.Clone(data);
        b.StartTimer();

        Sort(tmp);
        test.KeepAlive(tmp);
    }
}

pub func test_fuzz(f: *test::F) -> void {
    f.add("https://example.com");
    f.add("invalid://");

    f.fuzz(func(t: *test::T, raw: string) {
        if let u := ParseURL(raw) {
            t->require(u.String() != "");
        }
    });
}
```

`T` records failures and logs. `require` marks the current section failed but
continues. `section` creates a nested test path used by filters and reports.

| Member | Contract |
| --- | --- |
| `t->require(cond)` | Record a failure when `cond` is false; continue the section |
| `t->log(message)` | Attach a message to the current section output |
| `t->section(name, body)` | Run `body` under the nested path `<name>/<parent>` |

The runtime evaluates the active filter and skip rules at each `section`
boundary, so a selected subsection runs without running its unselected
siblings. The facade lowers `section` to `cora_test_section_enter` and
`cora_test_section_leave`; the body runs only when `enter` selects the subtree.

`B` exposes `N`, timer controls, allocation reporting, `SetBytes`, and custom
metrics. `F` registers seeds and typed fuzz callbacks.

| Member | Contract |
| --- | --- |
| `f.add(value)` | Register a seed of the callback's declared type |
| `f.fuzz(callback)` | Register the single typed property callback for this target |

All `f.add` calls must precede `f.fuzz`; exactly one callback is allowed per
fuzz target. `test.KeepAlive` is a module-level side-effect barrier that prevents
dead-code elimination in benchmarks.

### Tags and options

Tags may come from three places:

1. Automatic tags: `unit`, `integration`, `bench`, `fuzz`, the package name,
   and the target name.
2. Source attributes, when the attribute parser is enabled:
   ```cora
   [[test(tags = ["db", "slow"], timeout_ms = 5_000)]]
   [[test(ignore)]]                       // discovered but not run
   [[test(should_panic)]]                 // panic or trap is success
   [[test(serial)]]                       // never run concurrently
   [[bench(tags = ["memory"])]]
   [[fuzz(tags = ["parser"])]]
   ```
3. Manifest tags on a `[[test]]`, `[[bench]]`, or `[[fuzz]]` target.

File-level `#![test(tags = [...])]` applies a tag set to every entry in the file.
Tags are normalized to lowercase ASCII and must match
`[a-z0-9][a-z0-9_-]*`; invalid tags are diagnostics. `ignore`, `should_panic`,
`serial`, `timeout_ms`, and `hermetic` are per-entry options, not tags.
Attribute discovery is optional: naming conventions alone are valid and match
the reference file.

### Command line

```text
cora test [PATHS...] [--filter REGEX] [--skip REGEX] [--tag EXPR]...
          [--list] [--no-run] [--format human|json|junit]
          [--fail-if-no-tests] [--test-threads N] [--timeout MS]
          [--nocapture] [--exact] [--profile NAME] [--target TRIPLE]
          [--runner COMMAND] [--cache-test-results]
          [--shard INDEX/COUNT] [--jobs N]
          [--bench] [--benchtime DURATION] [--count N] [--benchmem]
          [--warmup MS] [--baseline PATH]
          [--save-baseline PATH] [--fail-on-regression PCT]
          [--fuzz PATTERN] [--fuzztime DURATION] [--fuzz-workers N]
          [--minimize] [--require-coverage]
          [--seed N] [--corpus DIR]
```

`cora bench` is the benchmark-oriented alias for `cora test --bench`; both use
the `bench` profile and include `benches/` targets. `cora test` runs ordinary
tests and the registered seed corpus of fuzz targets. `cora test --bench` runs
only benchmarks. `cora test --fuzz PATTERN` runs the mutational fuzzer for the
selected fuzz targets.

Filtering is applied to the canonical test path:

- `--filter` is a Go-style slash-separated regular expression. Each component
  matches one level of the test path; `t->section` adds a level. With `--exact`,
  the complete path must match literally.
- `--skip` removes matching tests and sections after `--filter`.
- `--tag` is repeatable. A test must satisfy every `--tag` argument. Inside one
  argument, `|` means or, `&` means and, `!` negates, and parentheses group:
  `--tag '(unit|integration)&!slow'`.
- `--shard 2/4` hashes the canonical test id and selects a stable quarter of the
  suite.
- `--list` prints entries without code generation or execution. It may parse
  changed files or reuse the cached `TestIndex`. It respects filters, tags,
  sharding, and the selected mode. It lists top-level entries; `t->section`
  paths are dynamic subtest names and are not enumerated without execution.

Canonical path examples for the reference project:

```text
cora-pro::test/calc::test
cora-pro::test/calc::test/calc [add]
cora-pro::test/calc::test_bench
cora-pro::test/calc::test_fuzz
```

## Architecture

### Pipeline placement

Test discovery is a build-time query over the AST. It is not a text scan and it
is not repeated by each backend:

```text
S03 AST
  |
  v
TestCollector (target independent)  -> TestIndex (cacheable discovery result)
  |
  v
S04 TestLowering (target independent)
  |  - validate signatures and tags
  |  - assign stable TestId and wrapper symbol
  |  - append wrapper bodies and TestEntry records to CIR
  v
CIR with tests + wrappers
  |
  +--> TestHarnessGen (per target, after layout) -> harness CIR/table
  |                                                       |
  +--> S05 -> S08 -> S11 -> S12 --------------------------+--> linker -> test binary
                                                          |
                                                          v
                                cora_test_<id> symbols + cora_test_table (one C ABI)
```

The discovery query key includes the AST digests, package identity, discovery
configuration, active `cfg(test)`, and the test ABI schema. Changing which tests
run (`--filter`, `--tag`, `--shard`) does not change the key. Changing a test
body, name, signature, or tag does.

### Why discovery stops at CIR

The AST is file-local and points into parser-owned arrays. It is the right place
to find declarations, but the wrong place for a linked ABI. CIR is serializable,
declaration-keyed, and target-independent. Once a wrapper is a CIR body, every
later stage treats it as an ordinary function:

- Sema resolves the `std::test` context types and checks the wrapper call.
- AIR lowering and borrow checking apply normally.
- MIR legalization sees the same C ABI signature for every backend.
- The C and LLVM backends can be compared by symbol table, not by re-reading
  source conventions.

A backend is forbidden to discover tests, rename wrappers, add hidden
parameters, or choose a different return type. It emits the CIR body it was
given.

### CIR additions

The following records extend CIR. They are serialized in a new schema revision;
the reader rejects an older schema and the cache key includes that schema.

```cpp
enum class TestKind : std::uint8_t {
    Test = 1,
    Benchmark = 2,
    Fuzz = 3,
};

enum class TestFlags : std::uint32_t {
    None         = 0,
    Ignore       = 1u << 0,
    ShouldPanic  = 1u << 1,
    Serial       = 1u << 2,
    Hermetic     = 1u << 3,
};

struct TestEntry {
    core::Digest id;                    // first 128 bits of the canonical hash
    std::uint32_t canonical_name;       // string index
    std::uint32_t display_name;         // string index
    std::uint32_t module_path;          // string index, relative and slash-normalized
    std::uint32_t function_name;        // string index
    std::vector<std::uint32_t> tags;    // string indices, sorted
    BIndex owner;                        // user function body
    BIndex wrapper;                      // generated C ABI wrapper body
    TestKind kind = TestKind::Test;
    std::uint32_t flags = 0;
    std::uint32_t timeout_ms = 0;        // 0 = use target/CLI default
    core::SourceSpan span{};
};
```

`CIR` gains `std::vector<TestEntry> tests`; these records are target-independent
and live in the production CIR. A target-aware `TestTable` description is
derived from them after layout is known. `Body` gains the declaration properties
the wrapper needs: `is_exported`, `abi = C`, `is_test_wrapper`, and
`test_index`. These are serialized with the body and survive CIR cache reuse. The
CIR verifier checks that every `TestEntry.owner` and `wrapper` is in range, the
wrapper has the exact C ABI signature, the owner is a function, and wrapper
symbols are unique. The harness CIR verifier separately checks the table data
object and its relocations.

### Stable names

Canonical identity is:

```text
<package-name>::<relative/module/path>::<source-function-name>
```

Module paths use `/`, never absolute paths or host separators. `TestId` is the
first 128 bits of:

```text
SHA-256("cora-test-id-v1\n" + canonical-identity)
```

The wrapper symbol is exactly:

```text
cora_test_<32 lowercase hexadecimal digits of TestId>
```

For example, `cora_test_9f86d081884c7d659a2feaa0c55ad015`. The C ABI is used on
every target; a backend must not add a Cora module prefix, C++ mangling, or
target-specific suffix. A collision with a different canonical identity is a
compile error, never a silent de-duplication. The same identity produces the
same wrapper symbol and descriptor contents on every backend; pointer width,
endianness, and relocations are the only target-dependent parts.

### Wrapper bodies are generated CIR, not source

`TestLowering` appends one wrapper body per test entry. Its logical form is:

```text
func cora_test_<id>() -> u32 extern "C" {
    frame  := cora_test_enter(kind, id0, id1, id2, id3)
    ctx    := cora_test_<t|b|f>_context(frame)
    result := 0
    if owner accepts ctx:
        result := normalize(owner(ctx))
    else:
        result := normalize(owner())
    return cora_test_leave(frame, result)
}
```

`normalize` maps `void` to `0`, `true` to `0` and `false` to `1`; a `u32`
return value is passed through. `cora_test_leave` fails the entry when the
recorded runtime state is failed or the normalized owner result is non-zero. The
wrapper is created with the owner's source span so diagnostics and debug
information point at the user's function.

The context is supplied by the runtime, not by the test binary's caller. This is
what lets every wrapper keep the required `uint32_t (*)(void)` signature even
though the user function receives `*T`, `*B`, or `*F`. The current frame is
thread-local inside the harness; tests that never run under the harness fail
cleanly instead of dereferencing an invalid context.

For type checking, `TestLowering` emits one typed context intrinsic per kind
(`cora_test_t_context`, `cora_test_b_context`, `cora_test_f_context`) whose CIR
result type is `*test::T`, `*test::B`, or `*test::F`. The C runtime may implement
all three with one shared `cora_test_context` entry; the distinction is only in
the CIR/type layer.

### Test ABI

All test-like wrappers have one function type:

```c
typedef uint32_t (*CoraTestFn)(void);
```

The result is exactly:

- `0` -- the test passed;
- `1` -- the test failed.

Any other value is treated as failure and reported as an ABI violation. A trap,
abort, or process termination is a failure detected by the runner, not a third
return status.

The runtime frame ABI is versioned separately from CIR:

```c
#define CORA_TEST_ABI_V1 1u

typedef struct CoraTestFrame CoraTestFrame;

CoraTestFrame *cora_test_enter(uint32_t kind,
                               uint32_t id0, uint32_t id1,
                               uint32_t id2, uint32_t id3);
void *cora_test_context(CoraTestFrame *frame);

uint32_t cora_test_section_enter(CoraTestFrame *frame, const char *name);
void cora_test_section_leave(CoraTestFrame *frame);

uint32_t cora_test_leave(CoraTestFrame *frame, uint32_t owner_result);

void cora_test_require(CoraTestFrame *frame, uint32_t condition,
                       const char *expression,
                       const char *file, uint32_t line);
void cora_test_log(CoraTestFrame *frame, const char *message);
```

`cora_test_enter` looks up the descriptor by id, initializes the typed context,
and installs the thread-local frame. It always returns a frame: when a wrapper is
invoked outside an active harness, it returns a detached frame that records
failures, so the wrapper returns `1` instead of dereferencing invalid state.
`cora_test_context` returns the `T`, `B`, or `F` view for the frame.

`cora_test_section_enter` appends a path component and returns `1` when the
section or one of its descendants is selected; `0` means the body must be
skipped. A selected body is bracketed by `cora_test_section_leave`, which pops
the component and finalizes the section's status. `cora_test_leave` finalizes
timers and allocation counters, clears the frame, and converts the recorded
state plus the normalized owner result into `0` or `1`.

The public `std::test` module may add convenience methods, but those methods are
ordinary Cora functions or calls to this stable C ABI. The runtime does not
depend on CIR, AST, a language runtime, or a backend's private type layouts.

### Test table

One read-only table is linked into each test binary. `TestHarnessGen` consumes
the target-independent `TestEntry` records after target layout is known, emits a
target-specific harness CIR with a `DataObject` named `cora_test_table`, and
sorts descriptors by canonical identity, never by filesystem order. The object
contains the descriptor array plus relocations to its strings and wrapper
functions; no backend constructs its own table. The table is target-specific
because it contains pointer-sized fields, but every backend for the same target
emits the same descriptor layout.

```c
typedef struct CoraTestDescV1 {
    uint32_t abi_version;
    uint32_t kind;
    uint32_t flags;
    uint32_t timeout_ms;
    uint8_t  id[16];
    const char *canonical_name;
    const char *display_name;
    const char *module_path;
    const char *function_name;
    const char *tags;          // comma-separated, sorted
    const char *source_path;   // package-relative, slash-normalized
    uint32_t source_line;
    uint32_t source_column;
    CoraTestFn fn;
} CoraTestDescV1;

typedef struct CoraTestTableV1 {
    uint32_t abi_version;
    uint32_t entry_count;
    const CoraTestDescV1 *entries;
    const char *package_name;
    const char *target_triple;
} CoraTestTableV1;

extern const CoraTestTableV1 cora_test_table;
```

The table uses only fixed-width integers, C pointers, and NUL-terminated UTF-8
strings. It has no `std::string`, no Cora layout-dependent fields, and no
optional trailing sections. A schema change increments the ABI version and
introduces `CoraTestTableV2`; objects built with different ABI versions are never
linked into one test binary.

The harness also exports:

```c
int cora_test_main(int argc, const char *const *argv);
```

`cora_test_main` accepts the selection and mode subset of the CLI (`--filter`,
`--skip`, `--tag`, `--exact`, `--shard`, `--test-threads`, `--timeout`,
`--list`, `--nocapture`, `--bench`, `--fuzz`, and the benchmark or fuzz timing
options) so the runtime can evaluate section filters and choose the execution
mode itself. Selection and mode are never passed as extra wrapper parameters.

A hosted target gets a generated `main` that calls `cora_test_main`. A test
target links the package library and selected test modules, never a user `main`
as the process entry point; if a binary package wants to test declarations in
its entry module, that module is compiled with `main` suppressed under
`cfg(test)`. A freestanding or wasm target gets the same entry through its
runner adapter. The runner never needs to understand the backend's object
format beyond the normal link/load step.

## Runtime and execution

### Harness protocol

The harness writes length-prefixed JSON events on stdout, each prefixed with a
reserved frame marker. Bytes outside a frame are test output and are attributed
to the currently running test. The frame includes a length and CRC so a test that
writes arbitrary bytes cannot corrupt the stream.

Event types include:

```text
run.start, test.start, test.section.start, test.output, test.section.finish,
test.finish, benchmark.start, benchmark.sample, benchmark.finish,
fuzz.seed, fuzz.crash, fuzz.new_interest, run.finish
```

Each event carries the canonical path, TestId, status, monotonic duration, and
an optional structured failure. The final `run.finish` event includes counts and
the process exit code. `--format json` prints the same records in a stable
machine-readable form; `--format junit` writes JUnit XML; `--nocapture` forwards
test output live as well as storing it.

### Ordering, isolation, and crashes

- Top-level entries run in canonical identity order by default.
- `--test-threads N` runs independent entries concurrently. Tests marked
  `serial` always run alone. Sections run inside their parent and inherit its
  concurrency.
- The runner records `test.start` before invoking a wrapper. If the process
  crashes, the current test is marked failed with the signal/exit code, and the
  runner restarts the remaining selected tests. This gives crash containment
  without requiring fork on every platform.
- Per-test timeout defaults come from the descriptor, then the target manifest,
  then `--timeout`. A timeout terminates the process tree and marks the test as
  failed.
- `should_panic` expects a caught panic; with `panic = "abort"` the runner
  reports that the option is unsupported instead of silently passing a crash.
- Test execution is not cached by default. A target explicitly marked
  `hermetic = true` may opt into `--cache-test-results`; the result key includes
  the binary digest, test id, runner version, arguments, selected environment,
  and declared fixture digests.

### Reports

Every run writes under:

```text
.cora-build/reports/test/<target>/<run-id>/
  results.jsonl
  junit.xml          # when requested
  output/<test-id>.log
  summary.json
```

The driver prints a compact human summary and exits:

- `0` when every selected test passed;
- `1` when at least one test failed;
- `2` for configuration, build, missing-runner, or protocol errors;
- `128 + signal` when the runner itself is terminated by a signal.

No tests matched is a successful empty run by default, with a warning. CI can
make it an error with `--fail-if-no-tests`.

## Benchmarks

Benchmarks use the same discovery, CIR wrapper, table, filters, tags, and ABI as
tests. `test_bench` is the reference spelling. The wrapper is still
`uint32_t (*)(void)`; the runtime places the current `B` view in the frame.

A benchmark source body follows Go's shape:

```cora
pub func test_bench(b: *test::B) -> void {
    let data := generateRandomSlice(10_000);
    b.ReportAllocs();
    b.ResetTimer();

    for (i := 0; i < b.N; i++) {
        let tmp := slices.Clone(data);
        Sort(tmp);
        test.KeepAlive(tmp);
    }
}
```

`B` provides:

| Member | Contract |
| --- | --- |
| `N: u64` | Iteration count chosen by the harness before each invocation |
| `ReportAllocs()` | Enable allocation and byte counters for this benchmark |
| `ResetTimer()` | Exclude setup completed so far |
| `StopTimer()` / `StartTimer()` | Exclude a region inside the measured body |
| `SetBytes(n: u64)` | Set bytes processed for throughput (B/s) |
| `ReportMetric(value, unit)` | Add a custom metric to the result |

`test.KeepAlive(value)` is a module-level side-effect barrier that prevents
dead-code elimination in benchmarks.

The calibration loop is deterministic for a given binary, seed, and target:

1. Run one warm-up invocation with `N = 1`; discard its timing.
2. Increase `N` through the sequence 1, 10, 100, ... until the measured sample
   reaches `--benchtime` or the maximum safe iteration count.
3. Choose `N` that lands inside the requested duration, run `--count` samples,
   and report the median together with the sample spread.
4. Reset allocation counters per sample when `ReportAllocs` is active.
5. Never merge timings from different `N` values into one result.

The defaults are `--benchtime 1s` and `--count 5`; `--warmup` extends the
discarded warm-up phase. A calibration that cannot reach a positive `N`, or a
benchmark that never measures a timed region, is reported as a benchmark error
rather than a zero result.

Results include nanoseconds per operation, bytes per operation, allocations per
operation when enabled, custom metrics, and a stable environment record (target,
CPU features, backend, compiler version, profile, seed). `--benchmem` enables
allocation counters for every selected benchmark, even when the body did not
call `ReportAllocs`. The `bench` profile inherits release optimization and
enables debug information. Benchmarks never run during an ordinary `cora test`;
`cora test --bench` or `cora bench` is explicit. Measurements are never cached.
Baselines are explicit files and a regression fails only with
`--fail-on-regression` and a stated tolerance.

## Fuzzing

Fuzz targets use `*test::F`, register seeds, and declare a typed callback:

```cora
pub func test_fuzz(f: *test::F) -> void {
    f.add("https://example.com");
    f.add("invalid://");

    f.fuzz(func(t: *test::T, raw: string) {
        if let u := ParseURL(raw) {
            t->require(u.String() != "");
        }
    });
}
```

`F` provides `add(value)` for seeds and `fuzz(callback)` for the property. The
supported value types are integers, booleans, strings, `[]u8`, and structs or
tuples composed of those types. The compiler records a deterministic type
schema for each callback at the `f.fuzz` call site; the runtime uses that schema
to encode seeds and decode mutations. Unsupported types are a compile error.

### Seed regression during `cora test`

Every registered seed is executed as a normal test subtest named
`<fuzz-target>/seed/<hash>`. A seed failure is an ordinary test failure and does
not start mutation. This is why the reference file's seed corpus is useful in
normal CI. The harness calls the fuzz wrapper once per seed with the frame in
seed mode; `f.add` re-registers deterministically and `f.fuzz` dispatches the
seed exactly once.

### Coverage-guided mode

`cora test --fuzz <pattern>` runs the mutator until `--fuzztime` expires or a
crash is found. The default duration is 10 seconds; `0` means run until
interrupted. The engine keeps a corpus under `testdata/fuzz/<target>/` and never
writes to source during a normal test run. An explicit campaign builds with the
`fuzz` profile unless `--profile` overrides it; seed regression during an
ordinary `cora test` uses the `test` profile.

Coverage is a stable C ABI, independent of the backend:

```c
void cora_fuzz_cov_hit(uint32_t guard_id);
```

Backends that advertise `fuzz_coverage` insert a call at each CIR basic block
with a stable guard id derived from the module, function, and block index, not
from a runtime address. The compiler links the callback from `builtin/fuzz/`.
Backends without coverage support can still run seed regression and
mutation-only fuzzing; `--require-coverage` turns the missing capability into an
error. This keeps C, LLVM, wasm, and custom backends on the same corpus format.

The mutator:

- starts from the seed corpus plus cached interesting inputs;
- uses a deterministic PRNG seeded by the corpus digest and `--seed`;
- applies insert, delete, change, splice, and dictionary mutations;
- caps input size and execution time;
- persists every candidate before execution so a crash can be reproduced;
- minimizes a crashing input with the same typed decoder;
- runs workers in separate processes so a trap, timeout, or memory exhaustion
  does not stop the campaign.

By default only crashing inputs are minimized. `--minimize` additionally
minimizes new interesting corpus entries before they are committed.

A crash is written to `testdata/fuzz/<target>/crash-<sha256>` and reported with
the test path and input hash. Reproducing it is:

```text
cora test --fuzz <target> --corpus testdata/fuzz/<target>
```

Campaign summaries and crash metadata are written to
`.cora-build/reports/fuzz/<target>/`; the reproducer bytes stay in the
content-addressed corpus.

Fuzz campaigns are deterministic for the same seeds, corpus, target, and seed
value. Worker interleaving does not affect the bytes of a saved crash or the
final corpus ordering.

## Caching and incremental behavior

- `TestIndex` is cached under a `test-index` namespace keyed by AST digests,
  package identity, discovery configuration, active `cfg` values, and the test
  schema.
- CIR test entries and wrappers are declaration-keyed like any other CIR body.
  A change to one test does not rebuild unchanged wrappers.
- The wrapper symbol is part of the CIR body name, so it is part of the body
  digest. Renaming a test changes its symbol and its cache entry; changing a
  filter does not.
- Test binaries and tables use the ordinary backend and link caches. The harness
  CIR is keyed by the target layout as well as the sorted test set; adding a test
  relinks the harness but does not rebuild unrelated production functions.
- Filter, tag, shard, `--list`, and `--no-run` are execution-plan inputs, not
  compilation keys. `--list` can be served from `TestIndex` when its key is
  current.
- Fuzz corpus entries are content-addressed and only added after verification.
  The corpus directory is a declared test input, so a fuzz campaign's starting
  state is reproducible.
- Reports and execution results live under `.cora-build` and are disposable.
  They never enter `.cora-cache` unless the target is hermetic and the user opted
  into result caching.

## Diagnostics

Test diagnostics use a new `Test` phase and a reserved `E6xxx` range so they do
not collide with lexer, parser, sema, MIR, or engine codes:

| Code | Meaning |
| --- | --- |
| `E6001` | invalid test-like function signature |
| `E6002` | duplicate canonical test identity / wrapper collision |
| `E6003` | invalid test tag |
| `E6004` | unknown test option or attribute |
| `E6005` | test-like declaration in an extern block or non-top-level position |
| `E6006` | unsupported fuzz callback type |
| `E6007` | no test runner configured for the target |
| `E6008` | invalid `--filter`, `--skip`, or `--tag` selection expression |
| `E6009` | backend does not provide the required fuzz coverage capability |
| `W6001` | discovered test is ignored |
| `W6002` | fuzz coverage unavailable; falling back to mutation-only unless `--require-coverage` |
| `W6003` | no tests matched the selection |

Every diagnostic points at the offending function, attribute, or manifest key
with a stable source span. A failed discovery or signature check fails the
target before any backend runs.

## Security and cross-target execution

- Test code is ordinary code and is not trusted more than a normal executable.
  The runner does not promise a sandbox. A future `--sandbox` mode may restrict
  filesystem, network, and environment access.
- Cross-target tests require `--runner`, a manifest runner, or a registered
  default runner for the triple. The runner protocol is the same framed harness
  stream, adapted by the runner. There is no silent host fallback.
- wasm targets export `cora_test_table` and `cora_test_main`; a WASI runner starts
  the module and forwards stdout. Freestanding targets use `harness = "none"` or
  a custom runner that provides the harness entry.
- Test source paths in artifacts and reports are package-relative and
  slash-normalized. Absolute paths, timestamps, and worker ids never enter table
  bytes or cache keys.

## Implementation plan

| Phase | Scope | Required tests |
| --- | --- | --- |
| T0 | `TestCollector`, file classification, canonical IDs, `--list`, filters, tags | Discovery/index tests against `examples/pro/test/calc.cora` |
| T1 | CIR `TestEntry`, wrapper generation, C backend, table/harness for hosted C, `std::test` T | CIR serialization, wrapper ABI, `calc` integration test |
| T2 | LLVM and custom backend conformance; symbol equality tests | Compare wrapper symbols and target-specific table bytes across backends |
| T3 | Runner protocol, crash resume, reports, filters/tags at runtime, cross-target adapters | Harness protocol, timeout, runner-missing diagnostics |
| T4 | Benchmarks: B API, calibration, reports, baselines | Calibration determinism, zero-work guard, metric tests |
| T5 | Fuzz seeds as regression tests, typed schema, corpus storage | Seed decoding and deterministic corpus tests |
| T6 | Coverage-guided fuzzing, workers, minimization | Coverage ABI, crash persistence, reproducibility |

File responsibilities are listed in [`files.md`](files.md); structs and process
catalogs are in [`structs.md`](structs.md) and [`processes.md`](processes.md).

## Worked example

For the reference project:

```text
examples/pro/
├── cora.toml
├── src/calc.cora
└── test/calc.cora
```

```sh
# Discover and list all entries without code generation.
cora test examples/pro --list

# Run the full discovered suite, including fuzz seed regressions.
cora test examples/pro

# Run only the add section, matching a name and a tag.
cora test examples/pro --filter 'calc \[add\]' --tag integration

# Build but do not execute.
cora test examples/pro --no-run

# Run benchmarks from the same test module.
cora test examples/pro --bench --filter calc

# Fuzz one target for 30 seconds.
cora test examples/pro --fuzz test_fuzz --fuzztime 30s
```

The compiler discovers `test`, `test_bench`, and `test_fuzz` from the AST. It
lowers three wrapper bodies into CIR with stable `cora_test_<id>` symbols and
three sorted table descriptors. The selected backend emits the wrappers and the
generated harness, the linker produces one test binary, and the harness runs the
selected entries. The runtime sees only the fixed C ABI and table layout, so the
same test source produces the same test symbols and descriptor layout whether it
was compiled by the C, LLVM, WebAssembly, or a custom backend.
