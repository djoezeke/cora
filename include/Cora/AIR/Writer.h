#ifndef CORA_AIR_WRITER_H
#define CORA_AIR_WRITER_H

#include <Cora/AIR/AIR.h>

#include <ostream>

namespace cora::air
{

    class AirWriter
    {
    public:
        static void write(const Air &air, std::ostream &os);
    };

} // namespace cora::air

#endif // CORA_AIR_WRITER_H
