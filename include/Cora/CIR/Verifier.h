#ifndef CORA_CIR_VERIFIER_H
#define CORA_CIR_VERIFIER_H

#include <Cora/CIR/CIR.h>

#include <string>

namespace cora::cir
{

class Verifier {
public:
    // Returns true on success; on failure, writes a message to `error`.
    static bool verify(const CIR& cir, std::string& error);
};

} // namespace cora::cir

#endif // CORA_CIR_VERIFIER_H
