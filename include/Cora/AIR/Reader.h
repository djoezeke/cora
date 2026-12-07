#ifndef CORA_AIR_READER_H
#define CORA_AIR_READER_H

#include <Cora/AIR/AIR.h>
#include <istream>

namespace cora::air
{

    class Reader {
public:
    static void read(AIR& air, std::istream& is);
};

} // namespace cora::air

#endif // CORA_AIR_READER_H
