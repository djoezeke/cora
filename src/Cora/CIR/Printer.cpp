#include <cora/CIR/Printer.h>
#include <iomanip>

namespace cora::cir {

static const char* tag_name(Inst::Tag tag) {
    switch (tag) {
        case Inst::Tag::int_literal:    return "int_literal";
        case Inst::Tag::float_literal:  return "float_literal";
        case Inst::Tag::string_literal: return "string_literal";
        case Inst::Tag::bin_op:         return "bin_op";
        case Inst::Tag::call:           return "call";
        case Inst::Tag::block:          return "block";
        case Inst::Tag::loop:           return "loop";
        case Inst::Tag::condbr:         return "condbr";
        case Inst::Tag::ret:            return "ret";
        default:                        return "unknown";
    }
}

void Printer::print(const CIR& cir, std::ostream& os) {
    os << "; CIR dump\n";
    for (size_t i = 0; i < cir.tags.size(); ++i) {
        os << std::setw(4) << i << ": " << tag_name(cir.tags[i])
           << "  data=0x" << std::hex << cir.data[i] << std::dec;

        // If a LazySrcLoc is present, show its tag.
        if (auto loc = cir.get_src(static_cast<uint32_t>(i))) {
            os << "  src=";
            switch (loc->tag) {
                case LazySrcLoc::Tag::ByteAbs:
                    os << "byte_abs(" << loc->abs << ")"; break;
                case LazySrcLoc::Tag::NodeOffset:
                    os << "node_offset(" << loc->node_offset << ")"; break;
                case LazySrcLoc::Tag::Unneeded:
                    os << "unneeded"; break;
                default:
                    os << "other"; break;
            }
        }
        os << "\n";
    }
}

} // namespace cora::cir