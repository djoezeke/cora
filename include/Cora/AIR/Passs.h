#ifndef CORA_AIR_PASS_H
#define CORA_AIR_PASS_H

#include <Cora/AIR/AIR.h>

#include <memory>

namespace cora::air
{

    class Pass
    {
    public:
        virtual ~Pass() = default;
        virtual std::string_view name() const = 0;
        virtual bool run(Air &air) = 0; // returns true if IR was modified
    };

    class PassManager
    {
    public:
        void add_pass(std::unique_ptr<Pass> pass);
        bool run(Air &air); // runs all passes until fixpoint
    };

} // namespace cora::air

#endif // CORA_AIR_PASS_H