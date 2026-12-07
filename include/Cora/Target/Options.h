#ifndef CORA_TARGET_OPTIONS_H
#define CORA_TARGET_OPTIONS_H

#include <string>

namespace cora {


struct TargetOptions {
    std::string cpu      = "generic";
    std::string features = "";           // "avx2,+sse4.2,-popcnt"
    int         optLevel = 0;
    bool        emitDebugInfo = false;
    bool        deterministic = true;
    EmitKind    emit = EmitKind::ObjectFile;
    std::string outputPath;
};


} // namespace cora

#endif // CORA_TARGET_OPTIONS_H
