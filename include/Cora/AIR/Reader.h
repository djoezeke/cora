#ifndef CORA_AIR_READER_H
#define CORA_AIR_READER_H

#include <Cora/AIR/AIR.h>

#include <istream>

namespace cora::air
{

    class AirReader
    {
    public:
        static Air read(std::istream &is);
        static void read(Air &air, std::istream &is);
    };

} // namespace cora::air

#endif // CORA_AIR_READER_H
