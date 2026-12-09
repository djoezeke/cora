#ifndef CORA_CIR_READER_H
#define CORA_CIR_READER_H

#include <Cora/CIR/CIR.h>

#include <istream>

namespace cora::cir
{
    class Reader
    {
    public:
        static void read(CIR &cir, std::istream &is);
        static std::optional<CIRView>
        view(std::span<const std::byte> bytes) noexcept
        {
            return CIRView::open(bytes);
        }
    };

} // namespace cora::cir

#endif // CORA_CIR_READER_H
