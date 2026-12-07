#ifndef CORA_TARGET_TRIPLE_H
#define CORA_TARGET_TRIPLE_H

#include "cora/Core/Result.h"
#include "cora/Core/Diagnostics.h"
#include <cora/AIR/AIRModule.h>
#include <cora/Target/Triple.h>
#include <cora/CodeGen/Info.h>
#include <string>
#include <string_view>
#include <vector>

namespace cora {

class Session;
class raw_ostream;

struct TargetOptions {
    std::string cpu      = "generic";
    std::string features = "";           // "avx2,+sse4.2,-popcnt"
    int         optLevel = 0;
    bool        emitDebugInfo = false;
    bool        deterministic = true;
    EmitKind    emit = EmitKind::ObjectFile;
    std::string outputPath;
};

struct BackendOutput {
    std::vector<std::string> artifacts;
    std::string              primaryArtifact;
};

// ---------------------------------------------------------------------------
// TargetMachine — the abstract class every target implements
// ---------------------------------------------------------------------------
class TargetMachine {
public:
    virtual ~TargetMachine() = default;

    TargetMachine(const TargetMachine&)            = delete;
    TargetMachine& operator=(const TargetMachine&) = delete;
    TargetMachine(TargetMachine&&)                 = default;
    TargetMachine& operator=(TargetMachine&&)      = default;

    // ---- Identity --------------------------------------------------------
    virtual const TargetTriple& triple()  const = 0;
    virtual std::string_view    name()    const = 0;
    virtual std::string_view    dataLayout() const = 0;

    // ---- TableGen-generated descriptions ---------------------------------
    // Concrete machines return the *concrete* subclass instances (e.g.
    // X86RegisterInfo) allocated at construction. These are stable for the
    // lifetime of the machine.
    virtual const TargetInfo&      targetInfo()      const = 0;
    virtual const RegisterInfo&    registerInfo()    const = 0;
    virtual const InstrInfo&       instrInfo()       const = 0;
    virtual const CallingConvInfo& callingConvInfo() const = 0;

    // Feature-dependent subtarget for a given (cpu, features) pair. Cached
    // by the concrete machine; may be called many times with the same key.
    virtual const SubtargetInfo& getSubtargetInfo(std::string_view cpu,
                                                  std::string_view features) const = 0;

    // Convenience: the subtarget selected by the function's AIR attributes
    // (e.g. #[target_feature(enable = "avx2")]). Falls back to the module
    // default when the function has no features.
    virtual const SubtargetInfo& getSubtargetFor(const AIRFunction& fn) const = 0;

    // ---- Lifecycle -------------------------------------------------------
    virtual Result<void> initialize(const TargetOptions& opts,
                                    Session& session) = 0;
    virtual Result<void> finalize() = 0;

    // ---- Module-level emission (AIR only) --------------------------------
    // beginModule is called once with the entire AIRModule. The machine
    // captures a reference (valid until endModule) for emitFunction lookups.
    virtual Result<void> beginModule(const AIRModule&, raw_ostream&) = 0;

    // Emit module-level declarations from AIR: struct layouts, globals,
    // extern prototypes. Must be called before any emitFunction.
    virtual Result<void> emitModuleDeclarations(const AIRModule&) = 0;

    // End-of-module epilogue: final verification, assembly/object emission,
    // file close. Returns the artifacts actually written.
    virtual Result<BackendOutput> endModule() = 0;

    // ---- Per-function emission -------------------------------------------
    // Called exactly once per function, in AIR module order unless the
    // machine reports supportsParallelEmit(). The AIRFunction must belong
    // to the module passed to beginModule().
    virtual Result<void> emitFunction(const AIRFunction&) = 0;

    // ---- Optional hooks with safe defaults -------------------------------
    virtual bool supportsParallelEmit() const noexcept { return false; }

    // Pre-emission preparation: legalization, calling-convention lowering,
    // register-class assignment. Default is a no-op.
    virtual Result<void> prepareFunction(const AIRFunction&) { return {}; }

    // Content hash of everything the machine consumed. Used by the
    // content-addressed cache. Concrete machines should override.
    virtual Result<std::string> inputHash(const AIRModule&) {
        return Result<std::string>::error("inputHash not implemented");
    }

protected:
    TargetMachine() = default;

    const TargetOptions& options() const noexcept { return options_; }
    Session&             session() const noexcept { return *session_; }
    DiagnosticsEngine&   diags()   const noexcept { return *diags_; }

    TargetOptions      options_{};
    Session*           session_ = nullptr;
    DiagnosticsEngine* diags_   = nullptr;
    raw_ostream*       out_     = nullptr;
    const AIRModule*   currentModule_ = nullptr;
};

} // namespace cora

#endif // CORA_TARGET_TRIPLE_H
