#ifndef CORA_AIR_LEGALIZE_H
#define CORA_AIR_LEGALIZE_H

#include <Cora/AIR/AIR.h>

namespace cora::air
{

    // Post-borrow-check legalisation for codegen.
    // Currently a no-op scaffold; individual passes will be added here.
    class AirLegalize
    {
    public:
        // Rewrite AIR in place into a form suitable for backend lowering.
        static void run(Air &air);
    };

} // namespace cora::air

#endif // CORA_AIR_LEGALIZE_H
