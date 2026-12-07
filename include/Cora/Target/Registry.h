#ifndef CORA_TARGET_REGISTRY_H
#define CORA_TARGET_REGISTRY_H

#include <cora/Target/Target.h>
#include <memory>

namespace cora {

class TargetRegistry {
public:
    static TargetRegistry& instance();
    void registerTarget(std::unique_ptr<Target>);
    const Target* getTargetForTriple(const TargetTriple&) const;
    std::unique_ptr<TargetMachine> createTargetMachine(
        const TargetTriple&, const TargetOptions&) const;
};

#define CORA_REGISTER_TARGET(Cls)                                             \
    namespace {                                                               \
    [[maybe_unused]] static const bool cora_target_reg_##Cls =                \
        (::cora::TargetRegistry::instance().registerTarget(                   \
             std::make_unique<Cls>()), true);                                 \
    }
} // namespace cora

#endif // CORA_TARGET_REGISTRY_H
