# Struct catalog

> Status: **Reference**. This is the exhaustive index of data structures that
> cross a stage boundary or are persisted/cached. Stage documents define the
> fields and invariants; this catalog names every struct, its producer and
> consumer, and whether it is content-addressed.

Naming conventions:

- `Id` types are opaque integer or digest-backed identities, never pointers.
- `Digest` is `cora::core::Digest` (SHA-256, 32 bytes) unless stated otherwise.
- A struct marked **cache** is serialized into the CAS or an action record.
- A struct marked **wire** crosses a backend/plugin/process boundary.
- A struct marked **session** is in-memory only.

## Core and source

| Struct | Purpose | Key fields | Producer -> consumer | Storage |
| --- | --- | --- | --- | --- |
| `FileID` | Source identity within a session | `uint32_t` | SourceManager -> all stages | session |
| `SourceSpan` | Byte range in a file | `file_id`, `start_offset`, `end_offset` | lexer/parser/AST/CIR -> diagnostics | cache-safe |
| `LineCol` | 1-based byte line/column | `line`, `column` | SourceFile -> diagnostics | session |
| `Utf8Location` | Unicode-aware location | `line`, `column` | SourceManager -> LSP | session |
| `Utf16Location` | UTF-16 location | `line`, `column` | SourceManager -> LSP | session |
| `SourceFile` | Immutable source buffer | id, path, content, line table | SourceManager -> lexer | session |
| `SourceManager` | Thread-safe file registry | file map, path map, mutex | session -> all stages | session |
| `Digest` | SHA-256 content identity | 32 bytes | all stages | cache/wire |
| `DigestHasher` | Digest hash-map support | none | containers | session |
| `SHA256` | Hashing primitive | state | FileHash/CAS | session |
| `FileHash` | File hashing helper | path, digest | source loader -> source graph | session |
| `SourceSnapshot` | Immutable source view | file, digest, size, paths, kind | source stage -> lexer/parser | cache |
| `SourceKind` | Cora/C header/generated/virtual | enum | source stage | cache |
| `ModuleId` | Stable module identity | package, logical path digest | resolver -> graph/sema | cache |
| `ModuleKind` | Source/C header/inline/generated | enum | resolver -> graph | cache |
| `ModuleNode` | Module graph node | id, kind, source, imports, scope | resolver -> planner/scheduler | cache |
| `ImportEdge` | Directed import | from, to, kind, span, alias | resolver -> graph | cache |
| `ImportKind` | Path/package/C header/builtin | enum | resolver | cache |
| `ModuleGraph` | Module DAG/SCCs | nodes, edges, topo order | resolver -> planner | session/cache |
| `ModuleResolver` | Import resolution service | package roots, include paths | planner -> source stage | session |
| `PathRemap` | Deterministic path mapping | root -> logical path | driver -> diagnostics/codegen | session |
| `FileWatcher` | OS file event source | roots, ignore rules | session -> watch | session |
| `FileEvent` | One watch event | path, kind, sequence | watcher -> session | session |
| `WatchBatch` | Debounced watch events | events, overflow, sequence | watcher -> session | session |

## Lexer

| Struct | Purpose | Key fields | Producer -> consumer | Storage |
| --- | --- | --- | --- | --- |
| `Token` | One lexical token | tag, loc, flag, payload union | lexer -> parser | cache |
| `Token::Tag` | Token kind | enum | all frontend | cache |
| `Token::Loc` | Byte range | start, end | lexer | cache |
| `TokenPool` | SoA token storage | tags, starts, ends, flags, values | lexer -> parser/AST | cache |
| `TokenStream` | Token cursor/view | pool, cursor, file, source | lexer -> parser | session |
| `StringInterner` | Interned spellings | strings, index map | lexer/CIR -> sema | cache/session |
| `Lexer` | UTF-8 scanner | config, source, offset, interner | driver -> tokens | session |
| `Lexer::IncrementalResult` | Re-lex statistics | prefix/suffix/relexed counts | lexer -> scheduler/tests | session |
| `LexerConfig` | Scanner options | escapes, limits, features | planner -> lexer | cache key |
| `TokenArtifact` | Serialized token stream | source digest, columns, strings | lexer -> CAS/parser | cache |

## Parser and AST

| Struct | Purpose | Key fields | Producer -> consumer | Storage |
| --- | --- | --- | --- | --- |
| `Node` | Compact AST node | tag, main_token, 12-byte data | parser -> CIR/printer | cache |
| `Node::Data` | Node payload union | child/extra/decl variants | parser -> CIR | cache |
| `Node::Tag` | AST node kind | enum | parser -> CIR | cache |
| `NodeList` | SoA node storage | tags, main tokens, data | parser -> AST consumers | cache |
| `AST` | Owned syntax tree | nodes, extra, tokens, source, decls, errors | parser -> CIR/]AST cache | cache |
| `DeclInfo` | Top-level declaration range | node/extra/token/byte ranges | parser -> incremental/CIR | cache |
| `IndexList` | Non-owning extra list view | items, count | AST -> CIR | session |
| `ParseError` | Stored syntax diagnostic | severity, id, span, message | parser -> AST/diagnostics | cache |
| `Parser` | Recursive-descent/Pratt parser | source manager, diagnostics, AST | scheduler -> AST | session |
| `Parser::IncrementalResult` | Reparse statistics | reused/reparsed counts | parser -> scheduler/tests | session |
| `ParserConfig` | Grammar/recovery options | limits, features, recovery mode | planner -> parser | cache key |
| `AstArtifact` | Serialized AST | token/ast digests, columns, decls, errors | parser -> CAS/CIR | cache |

## CIR

| Struct | Purpose | Key fields | Producer -> consumer | Storage |
| --- | --- | --- | --- | --- |
| `CIR` | Module container | bodies, strings, types, keys, digest | ASTGen -> sema/cache | cache |
| `Body` | One declaration unit | insts, extra, params, fields, roots, flags | ASTGen -> sema/AIR | cache |
| `Inst` | Structured instruction | tag, operands, op, payload, name, type, extra, span | ASTGen -> sema/AIR | cache |
| `InstList` | Columnar instruction storage | tag/operand/payload columns | Body -> passes | cache |
| `Param` | CIR parameter | name, type_ref, span | ASTGen -> sema | cache |
| `Field` | CIR struct/union field | name, type_ref, span | ASTGen -> sema | cache |
| `TypeRefInfo` | Syntactic type reference | kind, name, element, length, params, result | ASTGen -> sema | cache |
| `TypeRefKind` | Type reference kind | enum | ASTGen -> sema | cache |
| `ListView` | Non-owning CIR extra list | items, count | Body -> consumers | session |
| `GenCir` | Lowering context | cir, body, parent, break/continue, result loc | ASTGen -> lowerer | session |
| `ResLoc` | Result-location hint | kind/place | ASTGen -> AIR | session |
| `CIRIncrementalResult` | Reuse statistics | reused/rebuilt decls, reused_all | CIR stage -> scheduler | session |
| `CIRBuilder` | Safe CIR construction API | body/type/string allocators | lowerer -> CIR | session |
| `CIRVerifier` | CIR invariant checker | errors | CIR stage -> scheduler | session |

## Semantic analysis

| Struct | Purpose | Key fields | Producer -> consumer | Storage |
| --- | --- | --- | --- | --- |
| `Type` | Semantic type node | tag, ret, pointee, length, params, name | Types -> checker/layout | cache |
| `Types` | Type interning table | type vector, name map | sema -> all typed stages | session/cache |
| `Type::Id` | Interned type identity | `uint32_t` | typed IR | cache key component |
| `Symbol` | Named declaration | id, name, kind, type, def, visibility, flags | name resolver -> checker | cache |
| `SymbolId` | Stable symbol identity | digest/hash | interfaces/codegen | cache/wire |
| `DefId` | Definition identity | package/module/decl path | mono/AIR/MIR | cache/wire |
| `SymbolTable` | Scope stack | scopes, declarations | resolver/checker | session |
| `Visibility` | Public/private/crate | enum | resolver/interface | cache |
| `AbiKind` | Cora/C/C-unwind/etc | enum | sema/backend | cache |
| `Sema` | Analysis orchestrator | CIR, source manager, diagnostics, types, symbols | scheduler -> semantic unit | session |
| `NameResolver` | Name binding | CIR, symbol table, errors | sema -> symbols | session |
| `TypeChecker` | Type checking | CIR, types, symbols, errors | sema -> typed map | session |
| `PassManager` | Named semantic passes | pass list, result | sema -> semantic unit | session |
| `PassResult` | Pass output | CIR, errors, success | PassManager -> sema | session |
| `Layout` | Target layout | size, align, offsets, flags, digest | LayoutEngine -> AIR/MIR/ABI | cache |
| `LayoutEngine` | Layout computation | target descriptor, types | sema -> layouts | session |
| `CfgContext` | `cfg` predicate inputs | target, features, profile, env | planner -> sema | cache key |
| `CfgPredicate` | Parsed `cfg` expression | kind, key, value | parser/comptime -> Cfg | cache |
| `InterfaceBuilder` | Public surface extraction | semantic unit -> manifest | sema -> interface | session |
| `InterfaceManifest` | Public module surface | module, entries, dependencies, schema | sema -> dependents/cache | cache |
| `InterfaceEntry` | One public declaration | symbol, kind, linkage, signatures, attrs, layout | InterfaceBuilder -> dependents | cache |
| `InterfaceKind` | Export kind | enum | InterfaceBuilder | cache |
| `SemanticUnit` | Typed module result | declarations, types, layouts, instances, interface | sema -> AIR | cache |
| `GenericEnv` | Generic parameter environment | params, args, obligations, parent | mono/checker | session |
| `Constraint` | Generic/trait obligation | kind, subject, bound, span | checker -> mono | session |
| `TraitConstraint` | Named trait bound | trait symbol, type args | checker -> mono | session |

## Comptime and monomorphization

| Struct | Purpose | Key fields | Producer -> consumer | Storage |
| --- | --- | --- | --- | --- |
| `ConstKind` | Value kind | enum | evaluator -> consumers | cache |
| `ConstValue` | Typed constant | kind, type, variant data, digest | evaluator -> sema/mono/C import | cache |
| `EvalRequest` | Evaluation query | CIR/unit, function, args, target, limits | sema/mono -> evaluator | session |
| `EvalLimits` | Fuel/memory limits | steps, memory, depth, iterations | config -> evaluator | cache key |
| `EvalResult` | Evaluation result | value, diagnostics, steps, success | evaluator -> caller | session |
| `ComptimeEvaluator` | Const interpreter | CIR/unit, limits | sema/mono -> values | session |
| `ConstArtifact` | Cached constant | key, value, digest, diagnostics | evaluator -> CAS | cache |
| `InstanceKey` | Generic instance identity | definition, type/const/lifetime args, ABI, env | mono -> cache/AIR | cache key |
| `TypeArg` | Type argument | type digest | mono | cache key |
| `ConstArg` | Const argument | value digest | mono | cache key |
| `LifetimeArg` | Lifetime/region argument | erased/kind digest | mono | cache key |
| `InstanceId` | Canonical instance identity | digest of `InstanceKey` | mono -> AIR/MIR | cache/wire |
| `GenericParam` | Generic parameter declaration | kind, name, bounds, default | sema -> mono | cache |
| `GenericArg` | Concrete generic argument | type/const/lifetime | mono -> substitution | cache |
| `InstanceTable` | Instance dedup/index | map key -> instance artifact | mono -> scheduler | session/cache |
| `InstanceArtifact` | Cached instance | key, CIR/AIR, interface entries, diagnostics | mono -> CAS | cache |
| `GenericWorklist` | Pending instance queue | ordered keys, in-progress set | mono -> scheduler | session |

## Ownership and safety

| Struct | Purpose | Key fields | Producer -> consumer | Storage |
| --- | --- | --- | --- | --- |
| `PlaceId` | Place identity | `uint32_t` | AIR -> borrow | cache |
| `LoanId` | Borrow loan identity | `uint32_t` | borrow state | session |
| `RegionId` | Lifetime region identity | `uint32_t` | borrow solver | session |
| `Place` | Memory location | base, projections, type | AIR/borrow | cache/session |
| `Projection` | Place projection | kind, index/field | AIR/borrow | cache/session |
| `Loan` | Active borrow | id, place, kind, region, origin, active | borrow checker | session |
| `BorrowKind` | Shared/mutable/two-phase | enum | borrow checker | session |
| `BorrowState` | Dataflow state | loans, moves, init, drop flags, constraints | borrow checker | session |
| `MovePath` | Moved place | place, origin, partial | move analysis | session |
| `InitPath` | Initialized place | place, conditional flag | move analysis | session |
| `DropFlag` | Conditional drop state | place, initialized, drop kind | drop elaboration | AIR/MIR |
| `LifetimeConstraint` | Region outlives edge | subject, must_outlive, reason, span | lifetime solver | session |
| `ConstraintReason` | Why a constraint exists | enum | solver/diagnostics | session |
| `BorrowDiagnostic` | Safety error | code, primary, notes | checker -> diagnostics | cache |
| `BorrowErrorCode` | Stable safety code | enum | checker/diagnostics | cache |
| `BorrowNote` | Secondary explanation | kind, span, message | checker -> diagnostics | session |
| `BorrowChecker` | Safety analysis service | AIR, env, config | scheduler -> safety verdict | session |
| `SafetyArtifact` | Cached verdict | AIR digest, result, diagnostics, model digest | safety stage -> CAS | cache |
| `AutoTraitInfo` | Send/Sync derivation | type, send, sync, reason | checker -> interface | cache |

## AIR

| Struct | Purpose | Key fields | Producer -> consumer | Storage |
| --- | --- | --- | --- | --- |
| `AIRModule` | Typed function collection | digest, functions, types, errors | AIR lowerer -> passes/backend | cache |
| `AIRFunction` | One SSA function | def, instance, linkage, blocks, values, places, flags | AIR lowerer -> passes/MIR | cache |
| `AIRBlock` | Basic block | id, instructions, predecessors, successors, terminator | AIR lowerer -> passes | cache |
| `AIRValue` | SSA value | id, type, kind, defining instruction | AIR -> passes/MIR | cache |
| `AIRPlace` | Memory place | id, base, projections, type, alias class | AIR -> borrow/passes | cache |
| `AIRInstruction` | Typed instruction | tag, operands, result, type, span, flags | AIR -> passes/MIR | cache |
| `AIRType` | AIR type view | sema type/layout | AIR -> verifier/MIR | cache |
| `AIRValueKind` | Value origin | enum | AIR verifier | cache |
| `AIRTerminator` | Block terminator | kind, targets, values, span | AIR -> verifier | cache |
| `AIRPassManager` | Optimization pipeline | pass list, level | scheduler -> optimized AIR | session |
| `AIRPassResult` | Pass outcome | changed, errors, digest | pass manager -> scheduler | session |
| `AIRVerifier` | AIR invariant checker | errors, verified digest | AIR stage -> scheduler | session |
| `AIRArtifact` | Cached AIR | key, module, verifier digest, diagnostics | AIR stage -> CAS | cache |
| `AIRPrinter` | Stable AIR text | module -> string | debugging/emit | session |

## MIR and backend

| Struct | Purpose | Key fields | Producer -> consumer | Storage |
| --- | --- | --- | --- | --- |
| `MIRModule` | Target codegen unit | key, target, layout, functions, globals, symbols, relocations | MIR lowerer -> backend | cache |
| `MIRFunction` | Target function | def, symbol, CC, params, values, blocks, stack size | MIR lowerer -> backend | cache |
| `MIRBlock` | MIR basic block | id, instructions, terminator, preds/succs | MIR -> backend | cache |
| `MIRValue` | VReg/stack/immediate | id, kind, type, size | MIR -> regalloc/backend | cache |
| `MIRValueKind` | Value kind | enum | MIR/regalloc | cache |
| `MIRInst` | Target-level instruction | opcode, operands, flags, span | MIR -> backend | cache |
| `MIRTerminator` | MIR block terminator | kind, targets | MIR -> backend | cache |
| `MIRParam` | ABI-classified parameter | type, class, reg/stack location | MIR lowerer -> backend | cache |
| `MIRGlobal` | Global/static object | symbol, section, bytes, align | MIR -> backend | cache |
| `MIRSymbol` | Symbol declaration | name, binding, visibility, section | MIR -> object | cache |
| `MIRSection` | Output section | name, flags, align, data | MIR -> object | cache |
| `Relocation` | Relocation entry | kind, offset, symbol, addend | MIR/backend -> linker | cache/wire |
| `DataLayout` | Target layout summary | pointer/size/int widths, align, endian | target -> MIR/backend | cache key |
| `CallingConvention` | ABI classification | kind, param/return classes | target -> MIR | cache key |
| `MIRArtifact` | Cached MIR | key, module, verifier digest | MIR -> CAS/backend | cache |
| `RegisterAllocator` | Register allocation service | function, target, stats | MIR -> backend | session |
| `MIRVerifier` | MIR invariant checker | errors | MIR stage -> scheduler | session |
| `Backend` | Codegen interface | capabilities, emit, verify | registry -> scheduler | session |
| `BackendId` | Backend identity | enum/string | planner -> all | cache key |
| `BackendCapabilities` | Inputs/outputs/features | ids, targets, flags | plugin/registry -> planner | wire |
| `BackendInputKind` | CIR/AIR/MIR | enum | planner -> backend | session |
| `BackendOutputKind` | Object/source/wasm/etc | enum | backend -> publisher | session |
| `BackendInput` | Backend input bundle | unit, target, profile, IRs, interface, CAS | scheduler -> backend | session |
| `BackendOutput` | Backend output bundle | kind, bytes, deps, diagnostics, symbols, relocations | backend -> verifier/publisher | session/wire |
| `BackendContext` | Per-emit context | temp dir, limits, cancel token | scheduler -> backend | session |
| `BackendRegistry` | Backend lookup | built-ins, plugins, selections | session -> planner | session |
| `BackendSelection` | Requested backend | id, path, targets, features | planner -> registry | session |
| `CBackend` | Portable C emitter | CIR/AIR -> C source | scheduler -> codegen | session |
| `LLVMBackend` | LLVM emitter | MIR -> LLVM IR/object | scheduler -> codegen | session |
| `WasmBackend` | WebAssembly emitter | MIR -> wasm object/module | scheduler -> codegen | session |
| `CustomBackendEntry` | Plugin ABI entry | version, capabilities, emit, free | loader -> registry | wire |
| `ObjectInput` | Object cache key | unit, source, target, backend, flags | codegen -> ObjectCache | cache key |
| `ObjectArtifact` | Cached object | key, bytes, symbols, relocations | codegen -> CAS/linker | cache |
| `SymbolAddress` | Symbol address record | name, value, size, section, binding, object | object -> symbol cache/link | cache |
| `RelocationInfo` | Symbol/relocation metadata | symbol, kind, addend, offset | backend -> verifier/linker | cache/wire |
| `BackendVerifier` | Output verifier | format, symbols, relocations | codegen -> publisher | session |

## Linker

| Struct | Purpose | Key fields | Producer -> consumer | Storage |
| --- | --- | --- | --- | --- |
| `LinkOutputKind` | Executable/lib/wasm | enum | planner -> linker | cache key |
| `LinkInput` | One link input | artifact, kind, name, digest, group, order, flags | planner -> linker | cache key |
| `LinkInputKind` | Object/archive/shared/startup | enum | planner -> linker | cache key |
| `LinkPlan` | Ordered link request | unit, kind, target, inputs, libs, paths, options, entry | planner -> linker | cache key |
| `LinkOptions` | Link flags | PIE, relro, strip, build-id, map, LTO | planner -> linker | cache key |
| `LinkerDriver` | Linker interface | capabilities, link | registry -> scheduler | session |
| `LinkerCapabilities` | Linker support | formats, targets, flags | driver -> planner | session |
| `LinkResult` | Raw linker result | exit code, stdout/stderr, output bytes | linker -> verifier | session |
| `LinkArtifact` | Cached link | key, bytes, symbols, map, diagnostics | link stage -> CAS | cache |
| `SymbolAddressManifest` | Address cache | object digest, target, symbols, digest | linker -> build index | cache |
| `LinkUnitId` | Link unit identity | package/target/artifact | planner -> linker | cache key |

## Publishing

| Struct | Purpose | Key fields | Producer -> consumer | Storage |
| --- | --- | --- | --- | --- |
| `OutputKind` | Executable/lib/wasm/C/header/doc | enum | planner -> publisher | cache key |
| `OutputEntry` | One planned output | kind, logical name, relative path, artifact, mode, target, backend, component | planner -> publisher | cache key |
| `OutputPlan` | Canonical publish request | build, root, entries, policy, digest | planner -> publisher | cache key |
| `PublishPolicy` | Output permissions/overwrite/clean rules | mode policy, force, clean, install component | manifest -> publisher | cache key |
| `OutputLock` | Per-path write lock | path digest, owner, build id | publisher | session |
| `BuildManifest` | Reproducible build product record | schema, build, plan digest, versions, targets, outputs, inputs, dependencies, diagnostics, digest | publisher -> user/tools | cache/wire |
| `OutputRecord` | One published artifact | logical path, kind, digest, size, target, backend, stage key | publisher -> manifest | cache |
| `InputRecord` | One build input | logical path, digest, kind, target scope | planner -> manifest | cache |
| `TargetManifestEntry` | Per-target summary | triple, descriptor digest, backends, outputs | publisher -> manifest | cache |
| `DependencyRecord` | Resolved dependency | package, version, interface digest, features | resolver -> manifest | cache |
| `DiagnosticSummary` | Manifest diagnostic count/code summary | severity counts, codes, limit state | diagnostics -> manifest | cache |
| `PackageArchive` | Reproducible package output | format, member list, digest, build manifest digest | package -> publisher | cache |
| `InstallPlan` | Install destination mapping | component, source artifact, destination, mode, overwrite | install -> publisher | session |
| `PublishResult` | Publish outcome | manifest digest, written/skipped counts, diagnostics | publisher -> scheduler | session |

## Build scripts, builtins, tests, benchmarks, and packages

| Struct | Purpose | Key fields | Producer -> consumer | Storage |
| --- | --- | --- | --- | --- |
| `BuiltinModule` | Compiler-owned module | name, root, target scope, digest, hosted flag | sysroot -> resolver | cache key |
| `BuiltinRegistry` | Builtin/sysroot lookup | modules, target, compiler version | toolchain -> resolver | session/cache |
| `BuildScript` | Evaluated `build.cora` | path, digest, API version, declared env, plan digest | driver -> configure cache | cache |
| `BuildScriptContext` | Restricted host API context | workspace, manifest, lock, targets, cache/build roots | driver -> script | session |
| `BuildStep` | Declared custom action | id, program, args, inputs, outputs, deps, env, cache policy | build script -> planner | cache key |
| `BuildPlanExtension` | Targets/steps added by a script | generated sources, targets, steps, installs, digests | script runner -> planner | cache |
| `TestSpec` | Manifest test target | name, paths, harness, runner, profile, tags, hermetic | manifest -> test runner | cache key |
| `TestIndex` | Build-time AST discovery result | schema, source digests, discovered entries, classifier config | test collector -> planner/list | cache |
| `TestDecl` | One AST-level test-like declaration | kind, function node, name, tags, options, span | AST collector -> test lowering | session/cache |
| `TestEntry` | Target-independent CIR test record | id, names, tags, owner body, wrapper body, kind, flags, timeout, span | test lowering -> sema/backends | cache |
| `TestTable` | Linked descriptor table | ABI version, sorted descriptors, package, target | harness generator -> runtime | cache |
| `TestWrapper` | Generated C ABI body | `cora_test_<id>` symbol, no params, `u32` result, owner call | test lowering -> S05-S12 | cache |
| `TestCase` | Discovered runnable case | id, path, kind, tags, ignored, should_panic, serial, hermetic, timeout | TestIndex -> runner | session |
| `TestOptions` | Test invocation options | filter, skip, exact, tags, shard, list, no-run, threads, timeout, format, target, runner, cache-results | driver -> test runner | session |
| `TestResult` | One case result | status, duration, output, diagnostics, crash signal | runner -> summary | session |
| `TestSummary` | Test run summary | passed/failed/ignored counts, per-target results, exit code | runner -> driver | session (opt-in cache) |
| `BenchSpec` | Manifest benchmark target | name, path, harness, profile, tags, baseline | manifest -> benchmark runner | cache key |
| `BenchmarkCase` | Discovered benchmark | id, path, wrapper, tags, seed | TestIndex -> runner | session |
| `BenchmarkOptions` | Benchmark invocation options | filter, tags, warmup, count, benchtime, baseline, tolerance | driver -> benchmark runner | session |
| `BenchmarkResult` | One benchmark measurement | case, N, wall/cpu time, allocations, metrics, environment, samples | runner -> summary | session |
| `BenchmarkSummary` | Benchmark run summary | results, baseline delta, regression verdict | runner -> driver | session |
| `FuzzSpec` | Manifest fuzz target | name, path, tags, corpus dirs, seed | manifest -> fuzz runner | cache key |
| `FuzzCase` | Discovered fuzz target | id, path, wrapper, tags, seeds, type schema | TestIndex -> runner | session |
| `FuzzInput` | Content-addressed corpus entry | digest, bytes, schema digest, origin | corpus -> fuzz worker | cache/session |
| `FuzzOptions` | Fuzz invocation options | filter, tags, fuzztime, workers, seed, corpus, minimize | driver -> fuzz runner | session |
| `FuzzResult` | Fuzz campaign outcome | target, executions, coverage, new inputs, crashes, duration | runner -> summary | session |
| `FuzzCrash` | Reproducer | input digest, input bytes, test path, signal, minimized | fuzz worker -> report | cache |
| `PackageSource` | Dependency source | kind, registry/git/path, revision, checksum | manifest/lock -> resolver | cache key |
| `PackageRequirement` | One dependency requirement | name, version req, features, optional, dev/build kind | manifest -> resolver | cache key |
| `ResolvedPackage` | Pinned package | name, version, source, checksum, features, deps | resolver -> lockfile/planner | cache |
| `PackageGraph` | Resolved dependency graph | packages, edges, features, lock digest | resolver -> planner | cache |
| `RegistryIndex` | Registry metadata snapshot | records, digest, signature | registry -> resolver | cache |
| `RegistryClient` | Registry transport | endpoint, auth, fetch/search/publish | package manager -> registry | wire |
| `PackageFetch` | Downloaded package | archive digest, source, cache path, verified | fetcher -> cache | cache |
| `VendorPlan` | Explicit vendoring plan | packages, destination, checksums, mode | package manager -> publisher | session |
| `PackagePublish` | Package upload result | archive, metadata, registry response | package manager -> driver | session |

## Driver, events, and cache

| Struct | Purpose | Key fields | Producer -> consumer | Storage |
| --- | --- | --- | --- | --- |
| `Driver` | CLI adapter | argv -> session result | process -> session | session |
| `Session` | Long-lived services | config, manifest, sources, events, CAS, queries, registries | driver -> builds | session |
| `SessionConfig` | Session options | workspace, cache/build roots, build script, threads, watch, diagnostics | driver -> session | session |
| `BuildRequest` | User build request | targets, backends, packages, profile, kind, features | driver -> planner | cache key |
| `BuildOptions` | Normalized build flags | canonical options | planner -> units | cache key |
| `BuildUnit` | One compilation unit | id, package, module, target, profile, backend, features, scope, key | planner -> scheduler | session |
| `BuildUnitId` | Unit identity | digest/counter | planner -> tasks | cache key |
| `BuildPlan` | Full DAG | id, matrix, units, link units, tasks, diagnostics | planner -> scheduler | session/cache |
| `BuildMatrix` | Expanded combinations | packages x targets x profiles x backends | planner | session |
| `BuildResult` | Final build outcome | success, artifacts, diagnostics, stats | session -> driver | session |
| `CheckResult` | Check-only outcome | success, diagnostics | session -> driver | session |
| `BuildId` | Build identity | digest/counter | planner -> events | session |
| `BuildEpoch` | Cancellation generation | build, generation | watch/session -> tasks | session |
| `PackageId` | Package identity | name/version/digest | manifest -> all | cache key |
| `ProfileId` | Profile identity | name/digest | planner -> stages | cache key |
| `UnitKey` | Canonical unit key | package/module/target/profile/backend/features | planner -> cache/scheduler | cache key |
| `BuildIndex` | Previous build records | unit records, interfaces, symbols, plans | session -> fast path | session/cache |
| `Manifest` | Parsed `cora.toml` | package, workspace, deps, profiles, targets, interop, build, cache, tests, benches, package policy | driver -> planner | cache |
| `Workspace` | Workspace members | root, members, exclude | manifest -> planner | session/cache |
| `PackageSpec` | Package declaration | name, version, edition, root, features | manifest -> planner | cache |
| `Profile` | Build profile | opt, debug, LTO, panic, incremental, sanitizers | manifest -> units | cache key |
| `DependencySpec` | Dependency declaration | source, version, features, optional | manifest -> resolver | cache key |
| `TargetSpec` | Per-target config | triple, backends, features, sysroot, includes, linker | manifest -> planner | cache key |
| `Lockfile` | Resolved dependencies | package versions, digests, features | driver -> planner | cache key |
| `FeatureSet` | Canonical feature list | sorted names | planner -> units | cache key |
| `WatchOptions` | Watch config | debounce, roots, ignore | driver/session | session |
| `WatchState` | Watch session state | watched roots, snapshot map, sequence | session | session |
| `EventId` | Event identity | `uint64_t` | bus | session |
| `EventKind` | Event type | enum | all | session |
| `Event` | Immutable event | id, build, epoch, sequence, kind, payload | bus -> sinks/log | session |
| `EventBus` | Publish/subscribe | subscribers, log, mode | session -> all | session |
| `EventSink` | Subscriber interface | onEvent | bus -> UI/log | session |
| `Subscription` | Subscription handle | mask, sink | bus | session |
| `EventLog` | JSONL log/replay | file, sequence, records | bus -> explain | session |
| `TaskId` | Task identity | `uint64_t` | scheduler | session |
| `TaskKey` | Canonical task identity | stage, unit, stage key | scheduler | session |
| `Task` | Unit of work | id, key, epoch, deps, state, priority, run | planner -> scheduler | session |
| `TaskState` | Task lifecycle | enum | scheduler | session |
| `Scheduler` | DAG executor | tasks, workers, cancel | session -> all | session |
| `SchedulerStats` | Scheduling metrics | ready/running/done, cache hits | scheduler -> events | session |
| `CancelToken` | Cooperative cancel | atomic flag | session -> stages | session |
| `WorkerPool` | Worker threads | threads, queue | scheduler | session |
| `StageKeyInput` | Key derivation input | stage, schema, target, options, inputs | stages -> key | cache key |
| `StageKey` | Canonical stage key | stage, digests | stages -> action cache | cache key |
| `ArtifactManifest` | Artifact proof | key, content digest, size, producer, verification, deps | publisher -> CAS/action | cache |
| `VerificationRecord` | Verifier result | name, version, result, digest | verifier -> manifest | cache |
| `ActionRecord` | Key -> outputs | key, manifests, diagnostics, deps | action cache | cache |
| `ActionCache` | Action lookup | root, key index | cache service -> stages | session |
| `CacheKey` | Key alias | `Digest` | cache users | cache key |
| `CacheNamespace` | Cache domain | enum | cache users | cache key |
| `CachePolicy` | Read/write policy | enum | session -> cache | session |
| `CacheLookup` | Lookup result | hit, key, path, reason, content digest | CAS -> stages | session |
| `CacheWrite` | Write result | published, path, error | CAS -> publisher | session |
| `ContentAddressedStorage` | CAS service | root, policy | session -> all | session |
| `CIRLookup` | CIR lookup result | hit, key, path, artifact | CIR cache -> CIR stage | session |
| `ObjectCache` | Object cache wrapper | storage | codegen | session |
| `RemoteCache` | Remote cache interface | get/put | cache -> remote | wire |
| `CacheStats` | Hit/miss metrics | counters, bytes, time | cache -> events | session |
| `CacheGc` | Mark/sweep | roots, policy, dry run | CLI -> CAS | session |
| `DepInfo` | Dependency metadata | inputs, headers, interfaces | stage -> build index | cache |

## C interop and targets

| Struct | Purpose | Key fields | Producer -> consumer | Storage |
| --- | --- | --- | --- | --- |
| `CHeaderImporter` | Import orchestration | resolver, preprocessor, parser, mapper | source stage -> C import | session |
| `CHeaderInput` | Header cache key | path, token digest, includes, defines, target, version | importer -> cache | cache key |
| `CHeaderArtifact` | Cached preprocessed header | tokens, source map, diagnostics | importer -> CAS | cache |
| `CTranslationUnit` | Parsed C declarations | decls, includes, pragmas, diagnostics | C parser -> mapper | cache |
| `CDecl` | C declaration | kind, name, type, storage, attrs, span | C parser -> mapper | cache |
| `CDeclKind` | C declaration kind | enum | parser -> mapper | cache |
| `CType` | C type | kind, name, length, params, pointee, qualifiers | parser -> mapper | cache |
| `CTypeKind` | C type kind | enum | parser -> mapper | cache |
| `CInclude` | Include edge | path, system/local, span | parser -> dep info | cache |
| `CPragma` | Pragmas that affect import | kind, value, span | parser -> mapper | cache |
| `CDiagnostic` | C import diagnostic | code, span, message | C stages -> diagnostics | cache |
| `CPreprocessor` | Preprocessor service | include paths, defines, target | importer -> tokens | session |
| `CParser` | C declaration parser | tokens -> translation unit | importer -> mapper | session |
| `CTypeMapper` | C-to-Cora mapping | target layout, type table | importer -> CIR | session |
| `CAbiChecker` | C ABI/layout checks | target, decls, diagnostics | importer -> interface | session |
| `CImportUnit` | Synthetic C module | module id, interface, diagnostics | importer -> module graph | cache |
| `CImportArtifact` | Cached import | CIR decls, interface, ABI digest, dep info | importer -> CAS | cache |
| `CDepInfo` | Header closure | headers, defines, target, importer version | importer -> build index | cache |
| `CMacro` | Imported macro constant | name, value, type, span | preprocessor -> CIR | cache |
| `TargetTriple` | Canonical target identity | arch, vendor, os, env, abi | manifest/CLI -> target registry | cache key |
| `TargetDescriptor` | Target properties | widths, endian, ABI, formats, features, paths, backend defaults | registry -> all target stages | cache key |
| `DataModel` | LP64/LLP64/ILP32/etc | enum | target -> layout/MIR/C import | cache key |
| `Endianness` | Little/big | enum | target -> layout/codegen | cache key |
| `ObjectFormat` | ELF/Mach-O/COFF/Wasm | enum | target -> backend/linker | cache key |
| `ExecutableFormat` | ELF/Mach-O/PE/Wasm | enum | target -> linker | cache key |
| `UnwindModel` | DWARF/SEH/Wasm/none | enum | target -> MIR/linker | cache key |
| `ThreadModel` | POSIX/Windows/Wasm/none | enum | target -> codegen/runtime | cache key |
| `TargetRegistry` | Target lookup/load | built-ins, custom files | session -> planner | session |
| `CfgContext` | `cfg` evaluation input | target, features, profile, env | planner -> parser/sema | cache key |
| `TargetFeature` | CPU/OS feature | name, enabled | target -> backend/cfg | cache key |
| `AbiInfo` | Calling convention details | convention, classification, symbol rules | target/C import -> MIR | cache key |

## Incremental and diagnostics

| Struct | Purpose | Key fields | Producer -> consumer | Storage |
| --- | --- | --- | --- | --- |
| `QueryKey` | Query identity | stage, unit, inputs, context | stages -> query engine | cache key |
| `QueryResult` | Memoized result | artifact digest, dependencies, revision, success | query engine -> stages | session |
| `QueryEngine` | Query memoization | map, dirty set, revision | session -> all | session |
| `DependencyGraph` | Typed query edges | nodes, edges, SCCs | query engine -> invalidation | session/cache |
| `DependencyEdge` | One typed edge | from, to, kind | graph | session/cache |
| `EdgeKind` | Dependency kind | enum | graph | session/cache |
| `DirtySet` | Invalidated units | keys, reasons, generation | query engine -> scheduler | session |
| `ChangeClass` | Edit classification | kind, affected stages | watcher/parser -> invalidation | session |
| `UnitCacheRecord` | Persistent unit summary | unit key, stage keys, artifact digests, interface, symbols | build index | cache |
| `BuildIndex` | Persistent records | units, interfaces, deps, symbols, plans | session -> fast path | session/cache |
| `Revision` | Monotonic query revision | `uint64_t` | query engine | session |
| `Diagnostic` | Compiler message | id, severity, message, span, notes, fixes | all stages -> engine | cache |
| `DiagID` | Stable diagnostic code | enum | diagnostic table | cache key? no |
| `DiagnosticNote` | Secondary message | kind, span, message | diagnostics | session |
| `FixIt` | Machine-applicable edit | span, replacement | diagnostics | session |
| `DiagnosticEngine` | Thread-safe ingest/flush | config, buffer, emitters, counters | session -> all | session |
| `DiagnosticBuilder` | Fluent diagnostic construction | engine, id, severity, span | stages -> engine | session |
| `DiagnosticConfig` | Diagnostic policy | options, levels, limits | driver -> engine | session |
| `DiagnosticEmitter` | Output sink | format, source manager, stream | engine -> output | session |
| `DiagnosticFlagParser` | CLI diagnostic flags | argv -> config | driver -> engine | session |

## Maintenance rule

When a struct is added, changed, or removed:

1. update its stage document;
2. update this catalog row;
3. update `files.md` if it owns a new file;
4. update the cache schema if it is persisted;
5. add a verifier test if it crosses a stage boundary.
