# Event bus, scheduler, and task graph

> Status: **Proposed**. The current driver has no event bus or scheduler. This
> document defines the execution model that every stage and service follows.

Cora is event-driven in the concrete sense: stages do not call one another
directly and do not decide when to read a file, probe a cache, or launch a
backend. They consume task requests and emit typed events. The scheduler is the
only component that decides what runs, what waits, what is cancelled, and what
is committed.

## Why event-driven

- **Uniform incrementality.** A source change, a watch event, an IDE request, a
  cache invalidation, and a dependency rebuild all enter through the same event
  path.
- **Deterministic parallelism.** The scheduler owns the DAG and the merge order,
  so stage code does not need ad-hoc thread orchestration.
- **Observability.** Every transition is a typed event that can be logged,
  replayed, timed, and tested.
- **Cancellation.** A new build epoch can cancel stale work without unwinding
  arbitrary stage stacks.
- **Embedding.** An IDE, test runner, or language server can subscribe to the
  bus instead of scraping stdout.

Event-driven does not mean eventually consistent. A stage result is committed
only after its artifact is verified and published, and the scheduler never
reports a build as finished while a dependency is still running.

## Event model

```cpp
enum class EventKind : std::uint16_t {
    BuildStarted, BuildPlanned, BuildFinished, BuildCancelled,
    BuildScriptStarted, BuildScriptCompleted, BuildScriptFailed,
    SourceDiscovered, SourceLoaded, SourceChanged, SourceInvalidated,
    ModuleResolved, ModuleCycle, ModuleGraphUpdated,
    StageProbed, StageHit, StageMiss, StageStarted, StageCompleted,
    StageFailed, StageSkipped, StageCancelled,
    ArtifactProduced, ArtifactPublished, ArtifactVerified,
    DiagnosticReported, DiagnosticFlushed,
    CacheCorrupt, CacheEvicted, CacheGcStarted, CacheGcFinished,
    TaskEnqueued, TaskStarted, TaskFinished, TaskFailed, TaskCancelled,
    LinkPlanned, LinkStarted, LinkCompleted, LinkFailed,
    PublishStarted, PublishEntryWritten, PublishManifestWritten,
    PublishCompleted, PublishFailed,
    TestDiscovered, TestStarted, TestCaseStarted, TestCaseFinished, TestSkipped,
    TestFinished, TestFailed,
    BenchmarkStarted, BenchmarkCaseFinished, BenchmarkFinished, BenchmarkFailed,
    FuzzStarted, FuzzSeed, FuzzNewInterest, FuzzCrash, FuzzFinished, FuzzFailed,
    PackageResolved, PackageFetched, PackageVerified,
    PackageArchiveStarted, PackageArchiveCompleted, PackageArchiveFailed,
    PackagePublishStarted, PackagePublishCompleted, PackagePublishFailed,
    WatchBatch, WatchReset, TargetChanged, BackendSelected
};

struct Event {
    EventId id;
    BuildId build;
    BuildEpoch epoch;
    std::uint64_t sequence;     // monotonic within a build
    EventKind kind;
    std::uint64_t timestamp_ns; // observability only, never hashed
    std::optional<TaskId> task;
    std::optional<StageId> stage;
    core::Digest payload_digest;
    std::string payload_json;   // typed payload serialized canonically
};
```

Rules:

- Events are immutable after publication.
- `sequence` is assigned by a single event-bus writer per build. Worker threads
  submit events; the bus assigns order. Stage-local ordering is preserved.
- The event payload is typed schema-first. `payload_json` is a canonical
  encoding for logs and replay; it is not the source of truth for the compiler.
- `timestamp_ns` is for humans and profiling only. It never enters a cache key
  or artifact.
- A subscriber may not mutate compiler state outside its declared stage. Events
  are notifications, not callbacks that can rerun arbitrary work.
- Build-script, test, benchmark, fuzz, and package events use the same typed
  payload and canonical log as compiler events. Test, benchmark, and fuzz
  execution results and package fetch results are observability records, not
  cache entries unless the relevant policy explicitly says otherwise.
- Test, benchmark, and fuzz events carry the canonical test path and `TestId`.
  The framed harness stream in [`testing.md`](testing.md) is the process-level
  transport; these bus events are its scheduler-facing projection.

## Event bus

```cpp
class EventBus final {
public:
    Subscription subscribe(EventKindMask mask, EventSink sink);
    void publish(Event event);
    void flush();
    const EventLog &log() const;
};

class EventSink {
public:
    virtual void onEvent(const Event &event) = 0;
};
```

Guarantees:

- `publish` is thread-safe.
- Every subscriber sees events in sequence order for a given build.
- A slow subscriber exerts backpressure only on its own queue; the compiler
  never blocks on a UI/log consumer. If a subscriber exceeds its buffer, the bus
  drops optional telemetry events and records a dropped-event count. Lifecycle
  and diagnostic events are never dropped.
- Subscriber exceptions are caught, reported as a telemetry error, and do not
  fail the build.
- The bus can run in synchronous mode for deterministic tests (publish invokes
  sinks inline) and asynchronous mode for production.

## Task graph and scheduler

```cpp
enum class TaskState : std::uint8_t {
    Pending, Ready, Running, Blocked, Succeeded, Failed, Cancelled, Skipped
};

struct TaskKey {
    StageId stage;
    core::Digest unit;
    core::Digest stage_key;
    core::Digest canonical() const;
};

struct Task {
    TaskId id;
    TaskKey key;
    BuildEpoch epoch;
    std::vector<TaskId> dependencies;
    std::vector<TaskId> dependents;
    TaskState state = TaskState::Pending;
    std::uint32_t priority = 0;
    std::function<TaskResult()> run; // stage-specific closure
};

class Scheduler final {
public:
    void submit(Task task);
    void run(BuildEpoch epoch);
    void cancel(BuildEpoch epoch);
    void waitIdle();
    SchedulerStats stats() const;
};
```

Scheduling rules:

1. The planner creates initial tasks. Stages may append tasks for newly
   discovered dependencies (imports, generic instances, codegen units).
2. A task becomes `Ready` when every dependency has succeeded. A dependency
   failure marks the task `Skipped` unless the stage explicitly supports
   partial analysis.
3. `TaskKey` deduplication: if an identical task is already pending/running, the
   new request joins the existing result. This is essential for shared generics,
   C headers, and multi-target frontends.
4. Ready tasks are ordered by priority, then by canonical `TaskKey`. Priority
   favors cache probes, critical-path work, and user-visible diagnostics.
5. A fixed worker pool executes ready tasks. Thread count is explicit (default:
   hardware concurrency, capped by configuration).
6. A task result is committed only if its epoch is current. Results from a
   cancelled epoch are discarded after cleanup.
7. Completion never dictates merge order. Results are merged by canonical key.

## Worker pool

- `std::thread` plus a work-stealing deque, or an equivalent C++17 pool.
- No task may block indefinitely on another task. If a stage needs a dependency
  result, it returns a "blocked on task" result and the scheduler wires the edge.
- I/O tasks (file reads, C header imports, linker invocation) are isolated so
  they cannot starve CPU work.
- Stack size is configurable for deeply recursive parsing/type checking; the
  parser and evaluator also enforce explicit limits.
- Worker-local arenas reduce allocation contention; results are moved into
  canonical storage on commit.

## Build lifecycle

A successful build emits events in this shape:

```text
build.started
build.planned
target.selected (per unit)
source.discovered/loaded (as needed)
stage.probed (per stage/unit)
stage.hit | stage.miss
stage.started
stage.completed
artifact.produced
artifact.published
...
diagnostic.reported (when any)
diagnostic.flushed
link.planned
link.started
link.completed
publish.started
publish.entry.written
publish.manifest.written
publish.completed
build.finished
```

A failed build ends with `build.finished` carrying `succeeded=false`, the
diagnostic counts, and the failed unit list. `build.cancelled` is distinct from
failure.

## Cancellation

```cpp
struct BuildEpoch {
    BuildId build;
    std::uint64_t generation;
    bool isCurrent() const;
};

struct CancelToken {
    std::atomic<bool> cancelled{false};
    bool poll() const;
};
```

- A new watch batch or IDE request increments the generation.
- Long-running loops (lexing, parsing, type checking, optimization, C import)
  poll the token at coarse, bounded intervals.
- A cancelled task stops at a safe point, frees temporary state, and returns
  `Cancelled`. It never publishes.
- External processes (C compiler, linker) are terminated with a graceful
  timeout, then killed.
- A cancelled build leaves previous outputs and cache entries intact.
- Cancellation is cooperative: no stage uses asynchronous exceptions or
  `std::terminate`.

## Backpressure and event volume

- Lifecycle events are mandatory and unbounded only in the sense that they are
  proportional to units, not instructions.
- Progress/telemetry events (`stage.progress`, `codegen.progress`) are
  coalesced by time or percentage.
- Optional subscribers (logging, metrics, IDE progress) have bounded queues.
- The compiler never fails because a telemetry subscriber is slow.
- The event log can be disabled for performance; diagnostics still use the
  diagnostic engine's own buffering.

## Event log and replay

The event log is JSON Lines:

```json
{"seq":42,"build":"b-7","kind":"stage.completed","task":"t-19","stage":"parse","payload":{"unit":"...","nodes":812,"errors":0}}
```

- The log is written outside the cache/artifact tree.
- It includes the full build plan and all external input digests.
- Replay with `cora explain --event-log FILE` reconstructs the DAG and timing.
- Replay never reuses a cached artifact without rechecking its manifest; it is a
  diagnostic tool, not a trust mechanism.

## Determinism

- Event sequence is assigned by one writer, so logs are deterministic for the
  same execution. Parallel timing may change `timestamp_ns`, which is excluded
  from artifact hashes.
- Build results are merged in canonical key order, not event arrival order.
- A test mode uses a deterministic scheduler (single worker, seeded ready-queue
  order) to make race regressions reproducible.
- The event bus never influences an artifact digest.

## Failure handling

| Failure | Scheduler behavior |
| --- | --- |
| Stage diagnostic error | Task fails; dependents skip unless partial mode; build fails at end. |
| Verifier failure | Quarantine artifact, retry once from scratch, then fail unit as internal error. |
| Cache I/O error | Treat as miss if safe; if the build cannot proceed correctly, fail with code 3. |
| Worker panic/exception | Catch at task boundary, convert to internal diagnostic, fail unit. |
| Subscriber error | Log and continue; subscriber is isolated. |
| Cancellation | Mark pending/running tasks cancelled; wait for cooperative exit; no publish. |

## Watch mode integration

The watcher is an event source:

```text
watch.batch(events=[changed files], overflow=false)
  -> source.changed
  -> source.invalidated
  -> build.started(new epoch)
  -> dirty tasks only
```

A watcher overflow emits `watch.reset` and forces a full rescan/build. Debounce
windows are part of the watch configuration, not the cache key.

## Files

| File | Role | Status |
| --- | --- | --- |
| `include/cora/Events/Event.h` | Event kinds and payloads | Proposed |
| `include/cora/Events/EventBus.h` | Publish/subscribe/log | Proposed |
| `include/cora/Events/Scheduler.h` | Task graph and worker pool | Proposed |
| `include/cora/Events/Task.h` | Task/TaskKey/TaskState | Proposed |
| `include/cora/Events/CancelToken.h` | Cooperative cancellation | Proposed |
| `include/cora/Events/EventLog.h` | JSONL log and replay | Proposed |
| `src/cora/Events/EventBus.cpp` | Bus implementation | Proposed |
| `src/cora/Events/Scheduler.cpp` | Scheduler implementation | Proposed |
| `src/cora/Events/EventLog.cpp` | Log/replay implementation | Proposed |
| `tests/Cora/Events/` | Ordering/cancellation/determinism tests | Proposed |
