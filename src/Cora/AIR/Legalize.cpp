#include "Cora/AIR/Legalize.h"

namespace cora::air
{

    void AirLegalize::run(Air & /*air*/)
    {
        // Placeholder: future passes include:
        //  - lowering `cast` to explicit truncate/zero-extend/sign-extend
        //  - expanding `switch` into `branch` chains when a target lacks switch
        //  - normalising aggregates for the target ABI
    }

} // namespace cora::air