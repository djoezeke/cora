#include <Cora/CIR/Printer.h>

#include <iomanip>

namespace cora::cir
{

    void Printer::print(const CIR &cir, std::ostream &os)
    {
        os << "; CIR dump\n";
        for (std::size_t index = 0; index < cir.size(); ++index)
        {
            os << std::setw(4) << index << ": "
               << Inst::tag_name(cir.tags[index]) << "  data=0x"
               << std::hex << cir.data[index] << std::dec;

            if (const auto loc = cir.get_src(static_cast<uint32_t>(index)))
            {
                os << "  src=";
                switch (loc->tag)
                {
                case LazySrcLoc::Tag::ByteAbs:
                    os << "byte_abs(" << loc->abs << ')';
                    break;
                case LazySrcLoc::Tag::NodeOffset:
                    os << "node_offset(" << loc->node_offset << ')';
                    break;
                case LazySrcLoc::Tag::Unneeded:
                    os << "unneeded";
                    break;
                default:
                    os << "other";
                    break;
                }
            }
            os << '\n';
        }
    }

} // namespace cora::cir
