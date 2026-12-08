#ifndef CORA_AIR_VERIFIER_H
#define CORA_AIR_VERIFIER_H

#include <Cora/AIR/AIR.h>

#include <string>

namespace cora::air
{

    class AirVerifier
    {
    public:
        static bool verify(const Air &air, std::string &error);
    };

} // namespace cora::air
#endif // CORA_AIR_VERIFIER_H
