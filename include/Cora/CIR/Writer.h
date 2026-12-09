#ifndef CORA_CIR_WRITER_H
#define CORA_CIR_WRITER_H

#include <Cora/CIR/CIR.h>

#include <ostream>

namespace cora::cir
{
    class Writer
    {
    public:
        static void write(const CIR &cir, std::ostream &os);
    };

} // namespace cora::cir

#endif // CORA_CIR_WRITER_H
