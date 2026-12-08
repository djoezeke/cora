#ifndef CORA_CIR_PASS_H
#define CORA_CIR_PASS_H

#include <Cora/CIR/CIR.h>

#include <memory>

namespace cora::cir
{

    class Pass
    {
    public:
        virtual ~Pass() = default;
        virtual std::string_view name() const = 0;
        virtual bool run(CIR &cir) = 0; // returns true if IR was modified
    };

    class PassManager
    {
    public:
        void add_pass(std::unique_ptr<Pass> pass);
        bool run(CIR &cir); // runs all passes until fixpoint
    };

} // namespace cora::cir

#endif // CORA_CIR_PASS_H