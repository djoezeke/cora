#ifndef CORA_AIR_LOWERING_H
#define CORA_AIR_LOWERING_H

#include <Cora/AIR/AIR.h>
#include <Cora/AIR/Builder.h>
#include <Cora/CIR/CIR.h>

namespace cora::air
{

    class Lowerer
    {
    public:
        Lowerer(const cir::CIR &ast, air::Air &air);
        InstRef lower_function(const cir::CIR &cir, InstRef fn_ref);

    private:
        const cir::CIR &ast_;
        air::Air &air_;
        air::Builder builder_;
        std::unordered_map<cir::InstRef, InstRef> value_map_;
    };

} // namespace cora::air

#endif // CORA_AIR_LOWERING_H