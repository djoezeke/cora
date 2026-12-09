#ifndef CORA_CIR_PRINTER_H
#define CORA_CIR_PRINTER_H

#include <Cora/CIR/CIR.h>

#include <ostream>

namespace cora::cir
{

    class Printer
    {
    public:
        static void print(const CIR &cir, std::ostream &os);
    };

} // namespace cora::cir

#endif // CORA_CIR_PRINTER_H
