# Ownership, borrowing, and safety checking

> Status: **Partial**. `cora::sema::BorrowChecker` exists with basic checks over
> CIR. The typed-AIR ownership/lifetime analysis, move paths, drop elaboration,
> alias model, `Send`/`Sync` checks, and NLL-style region solving are target
> design.

Cora's safe subset is memory-safe and data-race-free. The borrow checker proves
those properties over typed AIR before optimization and code generation. It is
the semantic gate that lets later stages assume no use-after-free, no dangling
reference, no uninitialized read, and no conflicting mutable alias in safe code.

## Safety model

- Every value has one owner unless its type is `Copy`.
- Assigning or passing an owning value moves it. The source place becomes
  uninitialized and cannot be used until reinitialized.
- `&T` is a shared borrow; `&mut T` is an exclusive borrow.
- A mutable borrow excludes every other borrow of the same place for its
  lifetime.
- A reference may not outlive the storage it refers to.
- Reading uninitialized memory as a typed value is undefined behavior, even in
  `unsafe` code.
- Raw pointer dereference, pointer arithmetic, transmute, volatile access,
  inline assembly, and unchecked integer operations require `unsafe`.
- Unsafe code must still respect validity, provenance, and aliasing rules. It may
  not manufacture a reference to an invalid value.
- Data races are undefined behavior. Safe shared mutation requires a
  synchronization primitive, an atomic, or an explicit `unsafe` assertion.
- Destructors run deterministically at scope exit, on early return, and during
  unwinding when unwinding is enabled.

## Where it runs

Borrow checking runs on **typed AIR** because it needs:

- resolved places and projections;
- explicit control-flow edges;
- typed call signatures with lifetime relationships;
- move/copy/drop capabilities;
- `unsafe` operation markers;
- monomorphized concrete types and layouts.

CIR and the type checker provide the inputs. MIR and code generation consume the
verified result. A function-level cache unit is ideal: functions are independent
after monomorphization, and diagnostics can be parallelized.

## Core data structures

```cpp
using PlaceId = std::uint32_t;
using LoanId = std::uint32_t;
using RegionId = std::uint32_t;

struct Place {
    LocalId local;
    std::vector<Projection> projections; // field, index, deref, downcast
};

struct Loan {
    LoanId id;
    Place place;
    BorrowKind kind;        // Shared, Mutable, TwoPhase
    RegionId region;
    core::SourceSpan origin;
    bool active = true;
};

struct BorrowState {
    std::vector<Loan> loans;
    std::vector<MovePath> moved;
    std::vector<InitPath> initialized;
    std::vector<DropFlag> drop_flags;
    std::vector<LifetimeConstraint> constraints;
};

struct MovePath {
    Place place;
    core::SourceSpan origin;
    bool partial = false;
};

struct LifetimeConstraint {
    RegionId subject;
    RegionId must_outlive;
    ConstraintReason reason; // assignment, call, return, capture, drop
    core::SourceSpan span;
};

struct BorrowDiagnostic {
    BorrowErrorCode code;
    core::SourceSpan primary;
    std::vector<BorrowNote> notes; // loan origin, move origin, lifetime chain
};
```

Regions are solved with an NLL-style liveness/constraint graph. A loan is live at
a program point if its region is live there and the loan has not been killed by
a move or reborrow.

## Analysis pipeline

1. **Lower to places.** Convert AIR memory operations into place expressions.
   Normalize field/index projections and reborrows.
2. **Build CFG and liveness.** Compute live locals and loan candidates per
   basic block and program point.
3. **Move/initialization analysis.**
   - Mark moves; reject use of moved or partially moved places.
   - Track conditional initialization and drop flags.
   - Reinitialize on assignment/constructor.
   - Reject reads of uninitialized values except through `MaybeUninit`-style
     APIs that explicitly permit it.
4. **Region inference.** Generate lifetime constraints from assignments, calls,
   returns, borrows, captures, and drops. Solve for minimal live regions.
5. **Borrow checking.** Walk the CFG with a borrow state:
   - issuing a shared loan conflicts with active mutable loans;
   - issuing a mutable loan conflicts with every active loan of the same place;
   - moves conflict with active loans;
   - a loan may be reborrowed under the usual rules;
   - two-phase mutable borrows allow a temporary shared read during method-call
     evaluation but not across the call.
6. **Call-boundary checking.** At every call, verify that argument loans are
   live for the callee's parameter lifetimes and that the result's lifetime is
   compatible with the caller's constraints.
7. **Return checking.** A returned reference must be derived from a parameter or
   a `'static` value; it may not point to a local temporary.
8. **Drop elaboration.** Insert drop flags and conditional drops for partially
   initialized values. Verify `Copy` and `Drop` are not both implemented.
9. **`Send`/`Sync` checking.** At thread-spawn and channel boundaries, require
   `Send` for transferred values and `Sync` for shared references. Auto-trait
   computation follows fields, pointers, and explicit negative impls.
10. **Unsafe-boundary validation.** Type-check unsafe operations, record their
    contracts, and verify that safe code cannot call an unsafe function without
    an `unsafe` block or function boundary.
11. **Publish safety verdict.** On success, mark the AIR function as checked and
    attach the region/loan result for diagnostics and debug info. On failure,
    produce a negative artifact with diagnostics.

## Rules in detail

### Moves

- A move invalidates the entire place unless the type is `Copy`.
- Partial moves invalidate the moved fields and any use of the whole value.
- Moving out of a borrowed place is an error while the loan is live.
- Moving out of a `Drop` type requires the value to be fully initialized and
  not partially moved.
- A moved local may be reinitialized; its drop flag reflects the current state.

### Borrows

| Existing access | New shared borrow | New mutable borrow |
| --- | --- | --- |
| None | Allowed | Allowed |
| Shared loans | Allowed | Error while shared loan is live |
| Mutable loan | Error while mutable loan is live | Error |
| Move | Allowed after move | Allowed after move |

- Borrowing a temporary extends its lifetime only to the end of the enclosing
  statement unless temporary lifetime extension is explicitly specified.
- A mutable borrow may be coerced to a shared borrow at an explicit reborrow.
- Returning a reference from a function must satisfy the declared or elided
  lifetime relationship.
- A reference stored in a struct must carry a lifetime parameter that outlives
  the struct value.

### Initialization

- `let x: T;` is uninitialized until assignment; reading it is an error.
- `let x: T = expr;` is initialized after `expr` completes, including on the
  error/unwind path if the value was constructed.
- Conditional initialization produces a drop flag; dropping a partially
  initialized aggregate drops only initialized fields.
- `unsafe` may use `MaybeUninit<T>` to hold uninitialized bytes, but forming a
  `&T` before initialization is still invalid.

### Drops

- Drop order is reverse declaration order within a scope.
- Fields drop in declaration order unless `repr(C)`/layout rules require
  otherwise; the language documents the exact order.
- Early return, `break`, `continue`, and unwinding run the same drop
  elaboration.
- A type with a destructor is not implicitly `Copy`.
- `defer` and destructors are ordered deterministically; the borrow checker
  treats deferred captures as uses at the scope exit point.

### Unsafe

- `unsafe { ... }` suppresses raw-pointer alias checks, but not type, layout, or
  initialization validity.
- `unsafe func` places the contract on the caller. The body is still checked
  unless it contains explicit unsafe operations.
- FFI calls are unsafe by default unless the imported declaration is marked with
  a verified safe contract.
- Raw pointers carry provenance. Pointer arithmetic is allowed only within the
  allocation or object from which the pointer was derived.
- `transmute` requires equal size/alignment and a documented validity argument;
  it is always unsafe.

### Thread safety

- `Send`: a value may be transferred to another thread.
- `Sync`: a shared reference to the value may be shared across threads.
- Auto traits are derived from fields and pointees; raw pointers are neither
  `Send` nor `Sync` unless explicitly asserted in unsafe code.
- `Rc`/non-atomic reference counting is neither `Send` nor `Sync`; `Arc` requires
  its payload to be `Send + Sync`.
- Atomics and locks expose the memory orderings defined by the target model.
- The checker rejects a data race it can prove in safe code and documents the
  unsafe contract at synchronization boundaries.

## Aliasing model

Cora uses a provenance-based, stacked/tree-borrow-inspired model:

- Each reference has a provenance root (allocation/object) and a set of permitted
  accesses.
- A mutable reference grants exclusive access to its reachable bytes.
- A shared reference grants read-only access; interior mutability requires an
  explicit `UnsafeCell`-style type and is checked as an unsafe contract.
- Raw pointers do not participate in the safe borrow graph, but dereferencing
  them requires an unsafe context and a documented validity argument.
- Reborrows create child loans; the parent loan is suspended while the child is
  live.
- The exact model is versioned and part of the safety cache key. Changing it
  invalidates safety artifacts.

## Diagnostics

Representative codes:

| Code | Meaning |
| --- | --- |
| `err_use_after_move` | Use of a moved or partially moved place |
| `err_use_uninitialized` | Read of an uninitialized value |
| `err_borrow_conflict` | Shared/mutable or mutable/mutable conflict |
| `err_move_while_borrowed` | Move out of a borrowed place |
| `err_dangling_reference` | Reference may outlive its referent |
| `err_lifetime_mismatch` | Call/return/assignment lifetime constraint fails |
| `err_missing_lifetime` | API boundary needs an explicit lifetime relationship |
| `err_copy_drop` | Type implements both `Copy` and `Drop` |
| `err_not_send` | Value crosses a thread boundary without `Send` |
| `err_not_sync` | Shared reference crosses a thread boundary without `Sync` |
| `err_unsafe_required` | Unsafe operation outside an unsafe context |
| `err_invalid_unsafe_contract` | Unsafe API contract missing or inconsistent |
| `err_partial_move_drop` | Drop of a partially moved value |

Every diagnostic carries notes for the loan origin, move origin, lifetime
constraint chain, or unsafe contract. Notes are sorted deterministically.

## Optimization and cache

The safety result is a cache artifact:

```text
AIR digest, safety checker version, alias/lifetime model version,
target data model, trait/env digest, unsafe policy, language edition
```

A successful verdict is a small token plus optional loan/region metadata for
debug info. A failure artifact stores the diagnostics and the first conflicting
loan/move pair. The AIR optimizer may only run on AIR with a valid safety
verdict; it must preserve the checked properties.

## Events

- `safety.started` -- function/instance key.
- `safety.completed` -- checks run, function marked safe.
- `safety.failed` -- first diagnostic code and primary span.
- `safety.hit` -- cached verdict restored.
- `safety.unsafe.boundary` -- an unsafe API contract was checked.

## Parallelism

Borrow checking is per function/instance. It runs in parallel after AIR lowering
and monomorphization. Cross-function lifetime constraints are resolved from
already-verified interfaces, so the checker never needs a global fixpoint over
all functions. A changed signature invalidates the interface and all dependent
safety artifacts.

## Files

| File | Role | Status |
| --- | --- | --- |
| `include/cora/Sema/BorrowChecker.h` | Checker API and `BorrowError` | Present |
| `src/cora/Sema/BorrowChecker.cpp` | Current basic checks | Present |
| `include/cora/Sema/BorrowState.h` | Loans, places, regions, constraints | Proposed |
| `include/cora/Sema/MoveAnalysis.h` | Move/init/drop analysis | Proposed |
| `include/cora/Sema/LifetimeSolver.h` | NLL-style region inference | Proposed |
| `include/cora/Sema/AutoTraits.h` | `Send`/`Sync` derivation | Proposed |
| `src/cora/Sema/MoveAnalysis.cpp` | Move/init implementation | Proposed |
| `src/cora/Sema/LifetimeSolver.cpp` | Region solver | Proposed |
| `tests/Cora/Sema/BorrowChecker.test.cpp` | Borrow/ownership tests | Proposed |
