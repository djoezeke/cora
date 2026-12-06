# Compiler source and file map

> Status: **Reference**. This map covers every production, public-header, tool,
> test, build, and design file relevant to the compilation pipeline. Proposed
> files are listed where the pipeline design requires them; they do not exist
> yet.

## Ownership rules

- `include/cora/<Subsystem>/` is the public interface. Headers must be usable by
  tests and tools without linking the full driver.
- `src/cora/<Subsystem>/` is the implementation. Private helpers stay in an
  anonymous namespace or a private header under the same subsystem.
- A subsystem may depend only on lower-level subsystems. The intended order is:
  `Core -> Diag -> Lexer -> AST/Parser -> CIR -> Sema -> AIR -> MIR -> CodeGen
  -> Linker -> Driver`.
- `AGen` depends on AST + CIR; it is the lowering adapter, not a public layer.
- `Cache`, `Events`, `Target`, and `Incremental` are cross-cutting services.
  They may depend on Core/Diag but must not depend on the driver.
- `tools/cora` is the process entry point. It contains no compiler logic.
- `tests/Cora/<Subsystem>/` mirrors the subsystem layout and uses Catch2.
- Design docs live in `design/`; an empty design file is a placeholder, not a
  claim of implementation.

## Root and build files

| File | Role | Status |
| --- | --- | --- |
| `CMakeLists.txt` | Top-level project, C++17, CTest, subdirectories | Present |
| `src/CMakeLists.txt` | Compiler library targets (`CoraDiag`, `CoraLexer`, `CoraParser`, `Cora`) | Present |
| `tests/CMakeLists.txt` | Catch2 test target and test registration | Present |
| `tools/CMakeLists.txt` | Tools subdirectory | Present |
| `tools/cora/CMakeLists.txt` | `cora` executable target | Present |
| `AGENTS.md` | Repository working instructions | Present |
| `README.md` | User-facing project overview | Present |
| `LICENSE` | Apache-2.0 license | Present |
| `.clang-format` | Formatting rules for changed C++ | Present |
| `.clang-tidy` | Static analysis rules | Present |
| `.gitignore` | Ignores `.cora-cache/`, `.cora-build/`, and C++ build output | Present |
| `.gitmodules` | Dependency submodules | Present |
| `build.cora` | Cora-level build/test/bench entry point | Proposed |
| `cmake/` | CMake modules, toolchain files, packaging | Proposed |
| `builtin/` | Compiler-owned prelude, harnesses, runtime, build API, libc shims | Proposed |
| `lib/core/`, `lib/cora/` | Cora standard library | Present |
| `packages/` | First-party packages released through the registry | Proposed |
| `tests/projects/` | End-to-end Cora project fixtures | Proposed |
| `benchmarks/` | Compiler and language benchmarks | Proposed |
| `share/cora/targets/` | Built-in target descriptors | Proposed |
| `share/cora/sysroot/` | Generated/installed sysroot | Proposed |

## Public headers (`include/cora/`)

### Core

| File | Role | Stage |
| --- | --- | --- |
| `include/cora/Core/SourceLocation.h` | `FileID`, `SourceSpan`, `LineCol`, UTF-8/16 locations | S01 |
| `include/cora/Core/SourceFile.h` | Immutable source buffer and lazy line table | S01 |
| `include/cora/Core/SourceManager.h` | Thread-safe source registry and location resolution | S01 |
| `include/cora/Core/Digest.h` | SHA-256 digest value and hasher | cross-cutting |
| `include/cora/Core/SHA256.h` | SHA-256 primitive | cross-cutting |
| `include/cora/Core/FileHash.h` | File digest helper | S01 |
| `include/cora/Core/Interner.h` | Core string interning | S01/S02 |
| `include/cora/Core/ModuleNode.h` | Module identity/metadata | S01 (placeholder) |
| `include/cora/Core/ModuleGraph.h` | Module graph/SCC/topological order | S01 (placeholder) |
| `include/cora/Core/ModuleResolver.h` | Import/package/header resolution | S01 (placeholder) |
| `include/cora/Core/SourceSnapshot.h` | Immutable source view | S01 (proposed) |
| `include/cora/Core/PathRemap.h` | Deterministic path mapping | S00/S13 (proposed) |
| `include/cora/Core/FileWatcher.h` | Debounced watch events | S00/S01 (proposed) |

### Diagnostics

| File | Role | Stage |
| --- | --- | --- |
| `include/cora/Diag/Diagnostic.h` | Diagnostic/severity/note/fix-it model | all |
| `include/cora/Diag/DiagnosticCodes.h` | Stable diagnostic IDs | all |
| `include/cora/Diag/DiagnosticBuilder.h` | Fluent diagnostic construction | all |
| `include/cora/Diag/DiagnosticEngine.h` | Thread-safe buffering/flush/counters | all |
| `include/cora/Diag/DiagnosticEmitter.h` | Human/JSON/SARIF/null emitters | all |
| `include/cora/Diag/DiagnosticConfig.h` | Levels, filtering, limits | all |
| `include/cora/Diag/DiagnosticFlagParser.h` | CLI diagnostic flags | S00 |

### Lexer

| File | Role | Stage |
| --- | --- | --- |
| `include/cora/Lexer/Token.h` | Token tags, payload, flags | S02 |
| `include/cora/Lexer/TokenPool.h` | Structure-of-arrays token storage | S02 |
| `include/cora/Lexer/TokenStream.h` | Cursor, source association, backtracking | S02/S03 |
| `include/cora/Lexer/TokenNames.h` | Stable token spelling for diagnostics | S02 |
| `include/cora/Lexer/Interner.h` | Interned identifiers/literals | S02 |
| `include/cora/Lexer/Config.h` | Lexer options | S02 |
| `include/cora/Lexer/Lexer.h` | Scanner and incremental API | S02 |
| `include/cora/Lexer/TokenArtifact.h` | Serialized token artifact | S02 (proposed) |

### AST and parser

| File | Role | Stage |
| --- | --- | --- |
| `include/cora/AST/Node.h` | Node layout, tags, payload union | S03/S04 |
| `include/cora/AST/AST.h` | SoA AST, extra arena, decl ranges, builder | S03/S04 |
| `include/cora/AST/AstArtifact.h` | Serialized AST | S03 (proposed) |
| `include/cora/Parser/Parser.h` | Recursive-descent/Pratt parser and incremental API | S03 |
| `include/cora/Parser/Config.h` | Parser options, limits, recovery | S03 |
| `include/cora/Parser/AstArtifact.h` | AST cache artifact | S03 (proposed) |

### CIR and AST lowering

| File | Role | Stage |
| --- | --- | --- |
| `include/cora/CIR/CIR.h` | CIR container and data tables | S04 |
| `include/cora/CIR/Inst.h` | Instructions, bodies, type refs, extra lists | S04 |
| `include/cora/CIR/Reader.h` | Read binary CIR cache artifacts | S04 |
| `include/cora/CIR/Writer.h` | Write binary CIR cache artifacts | S04 |
| `include/cora/CIR/GenCir.h` | Lowering context and emit helpers | S04 |
| `include/cora/CIR/ResLoc.h` | Result-location abstraction | S04/S08 |
| `include/cora/CIR/Printer.h` | Debug printer | S04 |
| `include/cora/CIR/CIRVerifier.h` | CIR verifier | S04 (proposed) |
| `include/cora/AGen/ASTGen.h` | AST-to-CIR lowering | S04 |

### Sema, comptime, monomorphization, safety

| File | Role | Stage |
| --- | --- | --- |
| `include/cora/Sema/Sema.h` | Semantic analysis orchestrator | S05 |
| `include/cora/Sema/NameResolver.h` | Scope/name resolution | S05 |
| `include/cora/Sema/TypeChecker.h` | Type checking | S05 |
| `include/cora/Sema/Types.h` | Type table/canonicalization | S05 |
| `include/cora/Sema/SymbolTable.h` | Scopes and symbols | S05 |
| `include/cora/Sema/Values.h` | Semantic value helpers | S05 |
| `include/cora/Sema/PassManager.h` | Named semantic pass pipeline | S05 |
| `include/cora/Sema/ComptimeEvaluator.h` | Constant evaluation | S06 |
| `include/cora/Sema/Monomorphizer.h` | Generic instance discovery | S07 |
| `include/cora/Sema/BorrowChecker.h` | Borrow/safety checker API | S09 |
| `include/cora/Sema/Layout.h` | Target layout engine | S05 (proposed) |
| `include/cora/Sema/Interface.h` | Interface builder | S05 (proposed) |
| `include/cora/Sema/Constraints.h` | Generic/trait obligations | S05 (proposed) |
| `include/cora/Sema/ConstValue.h` | Compile-time value model | S06 (proposed) |
| `include/cora/Sema/ConstArtifact.h` | Cached const value | S06 (proposed) |
| `include/cora/Sema/InstanceKey.h` | Generic instance identity | S07 (proposed) |
| `include/cora/Sema/GenericEnv.h` | Generic environment/substitution | S07 (proposed) |
| `include/cora/Sema/InstanceArtifact.h` | Cached specialized instance | S07 (proposed) |
| `include/cora/Sema/BorrowState.h` | Loans/places/regions | S09 (proposed) |
| `include/cora/Sema/MoveAnalysis.h` | Move/init/drop analysis | S09 (proposed) |
| `include/cora/Sema/LifetimeSolver.h` | NLL-style region solver | S09 (proposed) |
| `include/cora/Sema/AutoTraits.h` | `Send`/`Sync` derivation | S09 (proposed) |

### AIR

| File | Role | Stage |
| --- | --- | --- |
| `include/cora/AIR/AIR.h` | AIR module, function, instruction, pass manager | S08/S10 |
| `include/cora/AIR/Type.h` | AIR type view | S08 |
| `include/cora/AIR/Value.h` | AIR values/places | S08 |
| `include/cora/AIR/Verifier.h` | AIR verifier | S08 |
| `include/cora/AIR/Liveness.h` | Liveness/dominance | S08/S10 |
| `include/cora/AIR/Legalize.h` | Target-independent legalization | S08/S10 |
| `include/cora/AIR/Printer.h` | Stable AIR text | S08 |
| `include/cora/AIR/AIRArtifact.h` | Serialized AIR | S08/S10 (proposed) |

### MIR

| File | Role | Stage |
| --- | --- | --- |
| `include/cora/MIR/MIR.h` | MIR model | S11 (placeholder) |
| `include/cora/MIR/Inst.h` | MIR instructions/terminators | S11 (proposed) |
| `include/cora/MIR/Type.h` | Target types/layout | S11 (proposed) |
| `include/cora/MIR/Verifier.h` | MIR verifier | S11 (proposed) |
| `include/cora/MIR/Lower.h` | AIR-to-MIR lowering | S11 (proposed) |
| `include/cora/MIR/Legalize.h` | Target legalization | S11 (proposed) |
| `include/cora/MIR/RegAlloc.h` | Register allocation | S11 (proposed) |
| `include/cora/MIR/Emit.h` | Object/assembly emission | S11/S12 (proposed) |
| `include/cora/MIR/MIRArtifact.h` | Serialized MIR | S11 (proposed) |

### Code generation and linker

| File | Role | Stage |
| --- | --- | --- |
| `include/cora/CodeGen/CBackend.h` | C backend API | S12 |
| `include/cora/CodeGen/ObjectInput.h` | Object cache key input | S12 |
| `include/cora/CodeGen/Backend.h` | Backend contract/capabilities | S12 (proposed) |
| `include/cora/CodeGen/BackendRegistry.h` | Backend registry/selection | S12 (proposed) |
| `include/cora/CodeGen/BackendInput.h` | Backend input bundle | S12 (proposed) |
| `include/cora/CodeGen/BackendOutput.h` | Backend output bundle | S12 (proposed) |
| `include/cora/CodeGen/LLVMBackend.h` | LLVM backend | S12 (proposed) |
| `include/cora/CodeGen/WasmBackend.h` | WebAssembly backend | S12 (proposed) |
| `include/cora/CodeGen/CustomBackend.h` | Custom plugin ABI | S12 (proposed) |
| `include/cora/Linker/LinkPlan.h` | Link plan/inputs/options | S13 (proposed) |
| `include/cora/Linker/LinkerDriver.h` | Linker interface | S13 (proposed) |
| `include/cora/Linker/SystemLinker.h` | System linker adapter | S13 (proposed) |
| `include/cora/Linker/LldLinker.h` | Bundled lld adapter | S13 (proposed) |
| `include/cora/Linker/WasmLinker.h` | wasm-ld adapter | S13 (proposed) |
| `include/cora/Linker/ArchiveWriter.h` | Deterministic archive writer | S13 (proposed) |
| `include/cora/Linker/SymbolAddress.h` | Symbol address manifest | S13 (proposed) |
| `include/cora/Linker/LinkArtifact.h` | Cached link result | S13 (proposed) |

### Publishing

| File | Role | Stage |
| --- | --- | --- |
| `include/cora/Publish/OutputPlan.h` | Output entries/plan/policy | S14 (proposed) |
| `include/cora/Publish/Publisher.h` | Publish orchestration | S14 (proposed) |
| `include/cora/Publish/BuildManifest.h` | Build manifest model | S14 (proposed) |
| `include/cora/Publish/Package.h` | Package/install planning | S14 (proposed) |
| `include/cora/Publish/OutputLock.h` | Per-path output locks | S14 (proposed) |

### Driver and session

| File | Role | Stage |
| --- | --- | --- |
| `include/cora/Driver/Driver.h` | CLI adapter | S00 |
| `include/cora/Driver/Session.h` | Session services | S00 (placeholder) |
| `include/cora/Driver/SessionConfig.h` | Session options | S00 (proposed) |
| `include/cora/Driver/Manifest.h` | `cora.toml` model | S00 (proposed) |
| `include/cora/Driver/Lockfile.h` | `cora.lock` model | S00 (proposed) |
| `include/cora/Driver/BuildPlan.h` | Request/plan/unit/matrix | S00 (proposed) |
| `include/cora/Driver/BuildIndex.h` | Previous build records | S00/cross-cutting (proposed) |
| `include/cora/Driver/Watch.h` | Watch mode | S00 (proposed) |
| `include/cora/Driver/BuildScript.h` | `build.cora` model and plan extensions | S00 (proposed) |
| `include/cora/Builtin/Registry.h` | Builtin module and sysroot registry | S00/S01 (proposed) |
| `include/cora/Test/TestDiscovery.h` | File classification and AST test collection | S03/S04 (proposed) |
| `include/cora/Test/TestManifest.h` | CIR test entries, tags, ids, and wrapper metadata | S04 (proposed) |
| `include/cora/Test/TestHarness.h` | Table/harness generation contract | S05/S12 (proposed) |
| `include/cora/Test/TestRunner.h` | Test discovery, harness, execution | S00/tool (proposed) |
| `src/cora/Test/TestDiscovery.cpp` | AST collector and deterministic test index | S03/S04 (proposed) |
| `src/cora/Test/TestLowering.cpp` | CIR wrappers and test entries | S04 (proposed) |
| `src/cora/Test/TestHarness.cpp` | Sorted table and harness CIR generation | S05/S12 (proposed) |
| `src/cora/Test/TestRunner.cpp` | Test execution and reports | S00/tool (proposed) |
| `include/cora/Bench/BenchmarkRunner.h` | Benchmark discovery, calibration, reports | S00/tool (proposed) |
| `src/cora/Bench/BenchmarkRunner.cpp` | Benchmark execution and calibration | S00/tool (proposed) |
| `include/cora/Fuzz/FuzzRunner.h` | Seed corpus, mutation, coverage, minimization | S00/tool (proposed) |
| `src/cora/Fuzz/FuzzRunner.cpp` | Fuzz campaign and corpus management | S00/tool (proposed) |
| `builtin/test/abi.h` | Versioned C test/frame/table ABI | S04/S12 (proposed) |
| `builtin/test/harness.cora` | Hosted/freestanding harness entry | S12 (proposed) |
| `builtin/bench/bench.c` | Benchmark frame, timers, allocation counters, calibration | S12 (proposed) |
| `builtin/fuzz/fuzz.c` | Seed decoder, mutation runtime, and corpus hooks | S12 (proposed) |
| `builtin/fuzz/coverage.c` | Backend-neutral coverage callback | S12 (proposed) |
| `include/cora/Package/PackageManager.h` | Resolve/fetch/lock/vendor/publish | S00/tool (proposed) |
| `include/cora/Package/Registry.h` | Registry index and client | S00/tool (proposed) |
| `include/cora/Package/PackageArchive.h` | Archive manifest and verification | S14/tool (proposed) |

### Cache, events, targets, interop, incremental

| File | Role | Stage |
| --- | --- | --- |
| `include/cora/Cache/ContentAddressedStorage.h` | CAS, namespaces, policies, lookup/write | cross-cutting |
| `include/cora/Cache/CacheKey.h` | Key aliases | cross-cutting |
| `include/cora/Cache/ObjectCache.h` | Object cache wrapper | S12/cross-cutting |
| `include/cora/Cache/StageKey.h` | Canonical stage key | cross-cutting (proposed) |
| `include/cora/Cache/ArtifactManifest.h` | Manifest/verification record | cross-cutting (proposed) |
| `include/cora/Cache/ActionCache.h` | Action records/lookup | cross-cutting (proposed) |
| `include/cora/Cache/RemoteCache.h` | Remote cache interface | cross-cutting (proposed) |
| `include/cora/Cache/CacheGc.h` | Mark/sweep/verify | cross-cutting (proposed) |
| `include/cora/Events/Event.h` | Event kinds/payloads | cross-cutting (proposed) |
| `include/cora/Events/EventBus.h` | Publish/subscribe/log | cross-cutting (proposed) |
| `include/cora/Events/Scheduler.h` | Task graph/worker pool | cross-cutting (proposed) |
| `include/cora/Events/Task.h` | Task/TaskKey/state | cross-cutting (proposed) |
| `include/cora/Events/CancelToken.h` | Cooperative cancellation | cross-cutting (proposed) |
| `include/cora/Events/EventLog.h` | JSONL log/replay | cross-cutting (proposed) |
| `include/cora/Target/TargetTriple.h` | Triple parse/canonicalize | S00/S05 (proposed) |
| `include/cora/Target/TargetDescriptor.h` | Target properties/ABI | S00/S05 (proposed) |
| `include/cora/Target/TargetRegistry.h` | Built-in/custom targets | S00 (proposed) |
| `include/cora/Target/DataLayout.h` | Size/alignment helpers | S05/S11 (proposed) |
| `include/cora/Target/Cfg.h` | `cfg` context/predicates | S05 (proposed) |
| `include/cora/Interop/CHeaderImporter.h` | C header import orchestration | S01/S05 (proposed) |
| `include/cora/Interop/CPreprocessor.h` | C preprocessor | S01/S05 (proposed) |
| `include/cora/Interop/CParser.h` | C declaration parser | S01/S05 (proposed) |
| `include/cora/Interop/CTypes.h` | C type/declaration model | S01/S05 (proposed) |
| `include/cora/Interop/CTypeMapper.h` | C-to-Cora mapping | S01/S05 (proposed) |
| `include/cora/Interop/CAbiChecker.h` | C ABI/layout checks | S01/S05 (proposed) |
| `include/cora/Interop/CHeaderArtifact.h` | Cached header artifact | S01/S05 (proposed) |
| `include/cora/Interop/CDepInfo.h` | Header dependency info | S01/S05 (proposed) |
| `include/cora/Incremental/QueryEngine.h` | Query memoization/invalidation | cross-cutting (proposed) |
| `include/cora/Incremental/QueryKey.h` | Query identity | cross-cutting (proposed) |
| `include/cora/Incremental/DependencyGraph.h` | Typed dependency edges | cross-cutting (proposed) |
| `include/cora/Incremental/DirtySet.h` | Dirty units/reasons | cross-cutting (proposed) |
| `include/cora/Incremental/BuildIndex.h` | Persistent unit records | cross-cutting (proposed) |
| `include/cora/Incremental/ChangeClass.h` | Edit classification | cross-cutting (proposed) |

## Implementation sources (`src/cora/`)

### Present

| File | Role | Stage |
| --- | --- | --- |
| `src/cora/Core/SourceManager.cpp` | Source registry | S01 |
| `src/cora/Core/SourceLocation.cpp` | Span/location helpers | S01 |
| `src/cora/Core/Digest.cpp` | Digest value/hasher | cross-cutting |
| `src/cora/Core/SHA256.cpp` | SHA-256 | cross-cutting |
| `src/cora/Core/FileHash.cpp` | File hashing | S01 |
| `src/cora/Lexer/Lexer.cpp` | UTF-8 scanner/incremental lexer | S02 |
| `src/cora/Lexer/Token.cpp` | Token helpers | S02 |
| `src/cora/Lexer/TokenStream.cpp` | Token cursor/view | S02 |
| `src/cora/Lexer/Interner.cpp` | String interning | S02 |
| `src/cora/AST/AST.cpp` | AST operations/dump/validate | S03 |
| `src/cora/Parser/Parser.cpp` | Parser/incremental parse | S03 |
| `src/cora/CIR/CIR.cpp` | CIR storage, reader and writer implementation | S04 |
| `src/cora/AIR/AIR.cpp` | AIR skeleton/semantic analyzer | S08 |
| `src/cora/Sema/Sema.cpp` | Semantic orchestrator | S05 |
| `src/cora/Sema/NameResolver.cpp` | Name resolution | S05 |
| `src/cora/Sema/TypeChecker.cpp` | Type checking | S05 |
| `src/cora/Sema/Types.cpp` | Type table | S05 |
| `src/cora/Sema/SymbolTable.cpp` | Symbol scopes | S05 |
| `src/cora/Sema/PassManager.cpp` | Semantic passes | S05 |
| `src/cora/Sema/ComptimeEvaluator.cpp` | Integer comptime evaluator | S06 |
| `src/cora/Sema/Monomorphizer.cpp` | Basic instance discovery | S07 |
| `src/cora/Sema/BorrowChecker.cpp` | Basic borrow checks | S09 |
| `src/cora/MIR/MIR.cpp` | MIR placeholder | S11 |
| `src/cora/CodeGen/CBackend.cpp` | Portable C emitter | S12 |
| `src/cora/Cache/ContentAddressedStorage.cpp` | CAS implementation | cross-cutting |
| `src/cora/Cache/ObjectCache.cpp` | Object cache | S12/cross-cutting |
| `src/cora/Driver/Driver.cpp` | Driver stub | S00 |
| `src/cora/Driver/Session.cpp` | Session placeholder | S00 |
| `src/cora/Diag/Diagnostic.cpp` | Diagnostic model | all |
| `src/cora/Diag/DiagnosticBuilder.cpp` | Fluent builder | all |
| `src/cora/Diag/DiagnosticCodes.cpp` | Stable code table | all |
| `src/cora/Diag/DiagnosticEmitter.cpp` | Emitter implementations | all |
| `src/cora/Diag/DiagnosticEngine.cpp` | Thread-safe engine | all |
| `src/cora/Diag/DiagnosticFlagParser.cpp` | CLI diagnostic flags | S00 |

### Proposed

| File | Role | Stage |
| --- | --- | --- |
| `src/cora/Core/ModuleGraph.cpp` | Module graph/SCC | S01 |
| `src/cora/Core/ModuleResolver.cpp` | Import resolution | S01 |
| `src/cora/Core/FileWatcher.cpp` | Watch event source | S01 |
| `src/cora/CIR/CIRVerifier.cpp` | CIR verifier | S04 |
| `src/cora/Sema/Interface.cpp` | Interface digest/builder | S05 |
| `src/cora/Sema/Layout.cpp` | Layout engine | S05 |
| `src/cora/Sema/Constraints.cpp` | Constraint solver | S05 |
| `src/cora/Sema/ConstValue.cpp` | Const value encoding/digest | S06 |
| `src/cora/Sema/InstanceKey.cpp` | Instance identity | S07 |
| `src/cora/Sema/GenericEnv.cpp` | Substitution/obligations | S07 |
| `src/cora/Sema/MoveAnalysis.cpp` | Move/init/drop analysis | S09 |
| `src/cora/Sema/LifetimeSolver.cpp` | Region solver | S09 |
| `src/cora/AIR/Verifier.cpp` | AIR verifier | S08 |
| `src/cora/AIR/AIRArtifact.cpp` | AIR serialization | S08 |
| `src/cora/AIR/Passes/*.cpp` | AIR optimization passes | S10 |
| `src/cora/MIR/Lower.cpp` | AIR-to-MIR lowering | S11 |
| `src/cora/MIR/Verifier.cpp` | MIR verifier | S11 |
| `src/cora/MIR/Passes/*.cpp` | MIR legalization/selection/regalloc | S11 |
| `src/cora/CodeGen/BackendRegistry.cpp` | Backend registry | S12 |
| `src/cora/CodeGen/LLVMBackend.cpp` | LLVM backend | S12 |
| `src/cora/CodeGen/WasmBackend.cpp` | WebAssembly backend | S12 |
| `src/cora/CodeGen/BackendVerifier.cpp` | Object/output verification | S12 |
| `src/cora/Linker/LinkPlanner.cpp` | Link plan construction | S13 |
| `src/cora/Linker/SystemLinker.cpp` | System linker adapter | S13 |
| `src/cora/Linker/WasmLinker.cpp` | Wasm linker | S13 |
| `src/cora/Linker/ArchiveWriter.cpp` | Deterministic archives | S13 |
| `src/cora/Publish/Publisher.cpp` | Atomic output publication | S14 |
| `src/cora/Publish/BuildManifest.cpp` | Canonical build manifest | S14 |
| `src/cora/Publish/Package.cpp` | Archive/install implementation | S14 |
| `src/cora/Driver/SessionImpl.cpp` | Session services | S00 |
| `src/cora/Driver/BuildPlanner.cpp` | Matrix/build DAG | S00 |
| `src/cora/Driver/Manifest.cpp` | Manifest parser | S00 |
| `src/cora/Driver/Lockfile.cpp` | Lockfile parser/validator | S00 |
| `src/cora/Driver/BuildScript.cpp` | Deterministic `build.cora` runner | S00 |
| `src/cora/Driver/Watch.cpp` | Watch loop | S00 |
| `src/cora/Builtin/Registry.cpp` | Builtin/sysroot resolution | S00/S01 |
| `src/cora/Test/TestDiscovery.cpp` | AST collection and test-index caching | S03/S04 |
| `src/cora/Test/TestLowering.cpp` | CIR wrappers and test entries | S04 |
| `src/cora/Test/TestHarness.cpp` | Sorted table and harness CIR | S05/S12 |
| `src/cora/Test/TestRunner.cpp` | Test execution and reports | S00/tool |
| `src/cora/Bench/BenchmarkRunner.cpp` | Benchmark calibration/reports | S00/tool |
| `src/cora/Fuzz/FuzzRunner.cpp` | Fuzz campaign/corpus | S00/tool |
| `src/cora/Package/PackageManager.cpp` | Resolve/fetch/lock/vendor | S00/tool |
| `src/cora/Package/Registry.cpp` | Registry index/client | S00/tool |
| `src/cora/Package/PackageArchive.cpp` | Package archive verification | S14/tool |
| `src/cora/Cache/StageKey.cpp` | Key derivation | cross-cutting |
| `src/cora/Cache/ArtifactManifest.cpp` | Manifest encoding | cross-cutting |
| `src/cora/Cache/ActionCache.cpp` | Action cache | cross-cutting |
| `src/cora/Cache/CacheGc.cpp` | GC/verify | cross-cutting |
| `src/cora/Events/EventBus.cpp` | Event bus | cross-cutting |
| `src/cora/Events/Scheduler.cpp` | Scheduler/worker pool | cross-cutting |
| `src/cora/Events/EventLog.cpp` | Event log/replay | cross-cutting |
| `src/cora/Target/TargetTriple.cpp` | Triple implementation | S00/S05 |
| `src/cora/Target/TargetRegistry.cpp` | Target registry/JSON | S00 |
| `src/cora/Target/DataLayout.cpp` | Layout helpers | S05/S11 |
| `src/cora/Interop/CHeaderImporter.cpp` | Header import | S01/S05 |
| `src/cora/Interop/CPreprocessor.cpp` | C preprocessor | S01/S05 |
| `src/cora/Interop/CParser.cpp` | C parser | S01/S05 |
| `src/cora/Interop/CTypeMapper.cpp` | Type mapping | S01/S05 |
| `src/cora/Interop/CAbiChecker.cpp` | C ABI checks | S01/S05 |
| `src/cora/Incremental/QueryEngine.cpp` | Query engine | cross-cutting |
| `src/cora/Incremental/DependencyGraph.cpp` | Dependency graph | cross-cutting |
| `src/cora/Incremental/BuildIndex.cpp` | Persistent index | cross-cutting |
| `src/cora/Incremental/ChangeClass.cpp` | Change classification | cross-cutting |
| `share/cora/targets/*.json` | Built-in target descriptors | S00/S05 |

## Tools

| File | Role | Status |
| --- | --- | --- |
| `tools/cora/main.cpp` | `cora` process entry point | Present |
| `tools/cora/CMakeLists.txt` | Executable target | Present |
| `tools/CMakeLists.txt` | Tools subdirectory | Present |
| `tools/cora/CommandLine.cpp` | CLI parser | Proposed |
| `tools/cora/Commands.cpp` | Command dispatch (build/check/run/test/...) | Proposed |

## Tests

| File | Covers | Status |
| --- | --- | --- |
| `tests/CMakeLists.txt` | Catch2 target/registration | Present |
| `tests/fixtures/syntax.cora` | Parser/syntax fixture | Present |
| `tests/Cora/Core/SourceLocation.test.cpp` | `FileID`/`SourceSpan`/merge | Present |
| `tests/Cora/Core/SourceFile.test.cpp` | Source buffers/line table | Present |
| `tests/Cora/Core/SourceManager.test.cpp` | Thread-safe registry/locations | Present |
| `tests/Cora/Lexer/Token.test.cpp` | Token layout/payload | Present |
| `tests/Cora/Lexer/TokenStream.test.cpp` | Cursor/backtracking | Present |
| `tests/Cora/Lexer/Lexer.test.cpp` | Scanning/literals/errors | Present |
| `tests/Cora/Lexer/IncrementalLexer.test.cpp` | Prefix/suffix/fence reuse | Present |
| `tests/Cora/Parser/AST.test.cpp` | Node/extra/span invariants | Present |
| `tests/Cora/Parser/Parser.test.cpp` | Grammar/recovery | Present |
| `tests/Cora/Parser/IncrementalParser.test.cpp` | Declaration reuse | Present |
| `tests/Cora/Sema/Sema.test.cpp` | Name/type/comptime/borrow basics | Present |
| `tests/Cora/Diag/Diagnostic.test.cpp` | Diagnostic model | Present |
| `tests/Cora/Diag/DiagnosticEngine.test.cpp` | Thread-safe buffering/flush | Present |
| `tests/Cora/Diag/DiagnosticEmitter.test.cpp` | Output formats | Present |
| `tests/Cora/Diag/DiagnosticConfig.test.cpp` | Filtering/levels | Present |
| `tests/Cora/Diag/DiagnosticFlagParser.test.cpp` | CLI flags | Present |
| `tests/Cora/CodeGen/CBackend.test.cpp` | C backend subset | Present |
| `tests/Cora/CIR/` | CIR/verifier/serialization | Proposed |
| `tests/Cora/AIR/` | AIR verifier/passes | Proposed |
| `tests/Cora/MIR/` | MIR lowering/legalization | Proposed |
| `tests/Cora/Cache/` | Hit/miss/corruption/GC | Proposed |
| `tests/Cora/Events/` | Ordering/cancellation/determinism | Proposed |
| `tests/Cora/Interop/` | C header/preprocessor/ABI | Proposed |
| `tests/Cora/Target/` | Triple/descriptor/cfg | Proposed |
| `tests/Cora/Incremental/` | Edit matrix/equivalence | Proposed |
| `tests/Cora/Linker/` | Link plan/archive/reproducibility | Proposed |
| `tests/Cora/Publish/` | Output atomicity/collision/reproducibility | Proposed |
| `tests/Cora/BuildScript/` | Determinism/sandbox/plan cache | Proposed |
| `tests/Cora/Test/` | Discovery/harness/runner/filtering | Proposed |
| `tests/Cora/Test/Discovery.test.cpp` | File classification, names, tags, canonical ids | Proposed |
| `tests/Cora/Test/TestAbi.test.cpp` | CIR wrappers, symbol/table stability, serialization | Proposed |
| `tests/Cora/Test/Runner.test.cpp` | Protocol, filters, timeout, crash resume | Proposed |
| `tests/Cora/Bench/` | Harness/profile/calibration/reporting | Proposed |
| `tests/Cora/Fuzz/` | Seeds, corpus, determinism, minimization | Proposed |
| `tests/Cora/Package/` | Resolution/lockfile/checksum/vendor | Proposed |
| `tests/Cora/Builtin/` | Sysroot precedence/shadowing | Proposed |
| `tests/projects/` | End-to-end project/workspace fixtures | Proposed |
| `benchmarks/Cora/` | Compiler/toolchain benchmark suite | Proposed |

## Design documents

| File | Role | Status |
| --- | --- | --- |
| `design/DESIGN.md` | Language overview and document map | Present |
| `design/README.md` | Design index, conventions, status legend | Present |
| `design/pipeline.md` | Canonical stage graph, IRs, cache boundaries | Present |
| `design/toolchain.md` | Driver, session, manifest, build graph, CLI, tests, benchmarks, packages | Present |
| `design/testing.md` | Test discovery, CIR test ABI, harness, filters/tags, benchmarks, fuzzing | Present |
| `design/structure.md` | Repository/project layout, builtins, cache/build roots | Present |
| `design/source.md` | Source manager and module graph | Present |
| `design/lexer.md` | Lexer stage | Present |
| `design/parser.md` | Parser stage | Present |
| `design/ast.md` | AST layout and invariants | Present |
| `design/cir.md` | CIR stage/IR | Present |
| `design/sema.md` | Name/type/layout analysis | Present |
| `design/comptime.md` | Compile-time evaluation | Present |
| `design/monomorphization.md` | Generic instantiation | Present |
| `design/borrow-checker.md` | Ownership/borrow/safety | Present |
| `design/air.md` | AIR and optimization | Present |
| `design/mir.md` | MIR and target lowering | Present |
| `design/backends.md` | LLVM/Wasm/C/custom backends | Present |
| `design/linker.md` | Assembly and linking | Present |
| `design/publish.md` | Output publication, manifests, packaging | Present |
| `design/c-interop.md` | C header import/export | Present |
| `design/cache.md` | CAS/action cache/manifests | Present |
| `design/events.md` | Event bus/scheduler/task graph | Present |
| `design/targets.md` | Target model and multi-target builds | Present |
| `design/incremental.md` | Incremental and reproducible builds | Present |
| `design/diagnostics.md` | Diagnostic engine/model | Present |
| `design/structs.md` | Struct catalog | Present |
| `design/processes.md` | Process catalog | Present |
| `design/files.md` | This file map | Present |
| `design/attributes.md` | Language attributes | Present |
| `design/keywords.md` | Strict/reserved keywords | Present |
| `design/cora.md` | Syntax/macros/functions notes | Present |
| `design/cora.toml` | Design manifest sample | Present |
| `design/grammer.ebnf` | Surface grammar (currently empty) | Placeholder |
| `design/grammer.cora` | Grammar sample (working-tree modified) | Present |

## Maintenance checklist

When adding a file:

1. Put the public interface under `include/cora/<Subsystem>/` and the
   implementation under `src/cora/<Subsystem>/`.
2. Add the file to the relevant CMake target in `src/CMakeLists.txt` (or
   `tools/cora/CMakeLists.txt` for the executable).
3. Add or update the stage doc and this map.
4. Add a test under `tests/Cora/<Subsystem>/` and register it in
   `tests/CMakeLists.txt` if it is a new test target.
5. If the file crosses a cache boundary, document its serialization schema and
   verifier in the stage doc and `structs.md`.
6. If the file introduces a new external input, add it to the stage key in
   `cache.md` and `incremental.md`.
7. If the file is generated, place it under `.cora-cache/` or `.cora-build/`
   and update [`structure.md`](structure.md); never write it into a source
   directory.
8. If the file belongs to `builtin/`, `lib/`, `tests/projects/`, or
   `benchmarks/`, update the ownership table in [`structure.md`](structure.md).
