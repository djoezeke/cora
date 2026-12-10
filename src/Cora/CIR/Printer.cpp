/**
 * @file Printer.cpp
 * @brief Implements the human-readable CIR text renderer.
 *
 * The printer decodes packed instruction payloads, resolves string-table
 * references, and emits one instruction per line. It is read-only and does not
 * require typed metadata, so it can dump both legacy and fully typed CIR.
 */

#include <Cora/CIR/Printer.h>

#include <cstring>
#include <iomanip>
#include <ostream>

namespace cora::cir
{
    namespace
    {
        /**
         * @brief Prints an instruction reference as `%N` or `void`.
         *
         * @param[in,out] out Destination stream.
         * @param[in] index Instruction index, or `UINT32_MAX` for none.
         */
        void print_ref(std::ostream &out, uint32_t index)
        {
            if (index == UINT32_MAX)
            {
                out << "void";
            }
            else
            {
                out << '%' << index;
            }
        }

        /**
         * @brief Prints a quoted string from the CIR string pool.
         *
         * @param[in,out] out Destination stream.
         * @param[in] cir Representation owning the string pool.
         * @param[in] offset Offset into the string pool.
         */
        void print_string(std::ostream &out, const CIR &cir, uint32_t offset)
        {
            out << std::quoted(cir.null_terminated_string(offset));
        }

        /**
         * @brief Prints a comma-separated list of instruction references.
         *
         * @param[in,out] out Destination stream.
         * @param[in] cir Representation owning the extra payload table.
         * @param[in] start First payload index.
         * @param[in] count Number of references to print.
         */
        void print_ref_list(std::ostream &out, const CIR &cir, uint32_t start,
                            uint32_t count)
        {
            for (uint32_t item = 0; item < count; ++item)
            {
                if (item != 0)
                {
                    out << ", ";
                }
                print_ref(out, cir.extra[start + item]);
            }
        }
    } // namespace

    void Printer::print(const CIR &cir, std::ostream &out)
    {
        out << "; CIR\n";
        for (std::size_t index = 0; index < cir.size(); ++index)
        {
            const InstRef ref = InstRef::make(static_cast<uint32_t>(index));
            const Inst::Tag tag = cir.tag(ref);
            const uint64_t data = cir.data_of(ref);
            const uint32_t first = static_cast<uint32_t>(data);
            const uint32_t second = static_cast<uint32_t>(data >> 32);

            out << '%' << index << " = " << Inst::tag_name(tag);
            switch (tag)
            {
            case Inst::Tag::int_literal:
                out << ' ' << static_cast<int64_t>(data);
                break;
            case Inst::Tag::float_literal:
            {
                double value = 0;
                std::memcpy(&value, &data, sizeof(value));
                out << ' ' << value;
                break;
            }
            case Inst::Tag::string_literal:
                out << ' ';
                print_string(out, cir, first);
                break;
            case Inst::Tag::bool_literal:
                out << (data != 0 ? " true" : " false");
                break;
            case Inst::Tag::char_literal:
                out << " U+" << std::hex << data << std::dec;
                break;
            case Inst::Tag::null_literal:
                break;
            case Inst::Tag::symbol:
                out << " @";
                print_string(out, cir, first);
                break;
            case Inst::Tag::symbol_ref:
                out << " @";
                print_string(out, cir, cir.extra[first]);
                out << '#';
                out << cir.extra[first + 1];
                break;
            case Inst::Tag::param:
            case Inst::Tag::alloca:
                out << ' ';
                print_string(out, cir, cir.extra[first]);
                out << ": ";
                print_string(out, cir, cir.extra[first + 1]);
                break;
            case Inst::Tag::function:
                out << " @";
                print_string(out, cir, cir.extra[first]);
                out << " -> ";
                print_string(out, cir, cir.extra[first + 1]);
                out << " params(";
                print_ref_list(out, cir, first + 3, second);
                out << ") body ";
                print_ref(out, cir.extra[first + 2]);
                break;
            case Inst::Tag::add:
            case Inst::Tag::sub:
            case Inst::Tag::mul:
            case Inst::Tag::div:
            case Inst::Tag::mod:
            case Inst::Tag::bit_and:
            case Inst::Tag::bit_or:
            case Inst::Tag::bit_xor:
            case Inst::Tag::shl:
            case Inst::Tag::shr:
            case Inst::Tag::eq:
            case Inst::Tag::neq:
            case Inst::Tag::lt:
            case Inst::Tag::lte:
            case Inst::Tag::gt:
            case Inst::Tag::gte:
            case Inst::Tag::and_:
            case Inst::Tag::or_:
                out << ' ';
                print_ref(out, first);
                out << ", ";
                print_ref(out, second);
                break;
            case Inst::Tag::neg:
            case Inst::Tag::not_:
            case Inst::Tag::bit_not:
            case Inst::Tag::load:
            case Inst::Tag::addr_of:
            case Inst::Tag::deref:
            case Inst::Tag::br:
            case Inst::Tag::ret:
                out << ' ';
                print_ref(out, first);
                break;
            case Inst::Tag::store:
                out << ' ';
                print_ref(out, first);
                out << ", ";
                print_ref(out, second);
                break;
            case Inst::Tag::field_access:
                out << ' ';
                print_ref(out, first);
                out << ", field#" << second;
                break;
            case Inst::Tag::index:
                out << ' ';
                print_ref(out, first);
                out << ", ";
                print_ref(out, second);
                break;
            case Inst::Tag::aggregate_init:
                out << " [";
                print_ref_list(out, cir, first, second);
                out << ']';
                break;
            case Inst::Tag::call:
                out << ' ';
                print_ref(out, cir.extra[first]);
                out << '(';
                print_ref_list(out, cir, first + 1, second);
                out << ')';
                break;
            case Inst::Tag::block:
            case Inst::Tag::loop:
                out << " [";
                print_ref_list(out, cir, first, second);
                out << ']';
                break;
            case Inst::Tag::condbr:
                out << ' ';
                print_ref(out, cir.extra[first]);
                out << " ? ";
                print_ref(out, cir.extra[first + 1]);
                out << " : ";
                print_ref(out, cir.extra[first + 2]);
                break;
            case Inst::Tag::len:
                out << ' ';
                print_ref(out, first);
                break;
            case Inst::Tag::cast:
                out << ' ';
                print_ref(out, cir.extra[first]);
                out << " as ";
                out << cir.type_display(cir.extra[first + 1]);
                break;
            case Inst::Tag::struct_type:
            {
                const uint32_t field_count =
                    first + 1 < cir.extra.size() ? cir.extra[first + 1] : 0;
                out << " @";
                print_string(out, cir, cir.extra[first]);
                out << " {";
                for (uint32_t field = 0; field < field_count; ++field)
                {
                    if (field != 0)
                    {
                        out << ", ";
                    }
                    print_string(out, cir, cir.extra[first + 2 + field * 2]);
                    out << ": ";
                    print_string(out,
                                 cir, cir.extra[first + 3 + field * 2]);
                }
                out << '}';
                break;
            }
            case Inst::Tag::invalid:
                break;
            }

            if (const auto src = cir.get_src(static_cast<uint32_t>(index)))
            {
                if (src->tag == LazySrcLoc::Tag::ByteAbs)
                {
                    out << " ; ";
                    if (!cir.source_file_name().empty())
                    {
                        out << std::quoted(cir.source_file_name()) << ':';
                    }
                    out << "byte " << src->abs;
                }
            }
            const ValueInfo info = cir.value_info_of(ref);
            if (info.type != 0)
            {
                out << " : " << cir.type_display(info.type);
                if (info.is_place)
                {
                    out << " place";
                }
            }
            out << '\n';
        }
    }

} // namespace cora::cir
