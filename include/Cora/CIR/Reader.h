#ifndef CORA_CIR_READER_H
#define CORA_CIR_READER_H

#include <Cora/CIR/CIR.h>
#include <istream>

namespace cora::cir
{

class Reader {
public:
    static void read(CIR& cir, std::istream& is);
};


} // namespace cora::cir

#endif // CORA_CIR_READER_H
