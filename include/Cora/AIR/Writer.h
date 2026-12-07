#ifndef CORA_AIR_WRITER_H
#define CORA_AIR_WRITER_H

#include <Cora/AIR/AIR.h>

#include <ostream>

namespace cora::air
{

        class Writer {
public:
    static void write(const AIR& air, std::ostream& os);
};

} // namespace cora::air

#endif // CORA_AIR_WRITER_H
