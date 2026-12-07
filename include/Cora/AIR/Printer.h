#ifndef CORA_AIR_PRINTER_H
#define CORA_AIR_PRINTER_H

#include <Cora/AIR/AIR.h>

#include <ostream>

namespace cora::air
{

class Printer {
public:
    static void print(const AIR& air, std::ostream& os);
};

} // namespace cora::air

#endif // CORA_AIR_PRINTER_H
