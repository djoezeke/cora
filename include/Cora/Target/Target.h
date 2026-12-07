#ifndef CORA_TARGET_TARGET_H
#define CORA_TARGET_TARGET_H

#include <cora/Target/TargetMachine.h>
#include <memory>

namespace cora {

class Target {
public:
    virtual ~Target() = default;

    virtual std::string_view name() const = 0;
    virtual std::string_view shortName() const = 0;

    // True if this target can handle the given triple's architecture.
    virtual bool hasTriple(const TargetTriple&) const = 0;

    // Construct a TargetMachine for this architecture.
    virtual std::unique_ptr<TargetMachine>
        createTargetMachine(const TargetTriple&,
                            const TargetOptions&) const = 0;
};

} // namespace cora

#endif // CORA_TARGET_TARGET_H
