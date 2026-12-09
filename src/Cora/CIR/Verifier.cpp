#include <Cora/CIR/Verifier.h>

#include <sstream>

namespace cora::cir
{
    namespace
    {
        [[nodiscard]] bool valid_string(const CIR &cir, uint32_t offset)
        {
            if (offset >= cir.string_bytes.size())
            {
                return false;
            }
            for (std::size_t index = offset; index < cir.string_bytes.size();
                 ++index)
            {
                if (cir.string_bytes[index] == '\0')
                {
                    return true;
                }
            }
            return false;
        }

        [[nodiscard]] bool valid_extra_range(const CIR &cir, uint32_t start,
                                             uint64_t count)
        {
            return start <= cir.extra.size() &&
                   count <= cir.extra.size() - start;
        }

        [[nodiscard]] bool valid_ref(const CIR &cir, uint32_t index)
        {
            return cir.valid_ref(InstRef::make(index));
        }

        [[nodiscard]] std::string instruction_error(std::size_t index,
                                                    const char *reason)
        {
            std::ostringstream message;
            message << "instruction " << index << ' ' << reason;
            return message.str();
        }
    } // namespace

    bool Verifier::verify(const CIR &cir, std::string &error)
    {
        error.clear();
        if (!cir.invariants_hold())
        {
            error = "CIR storage invariants are not satisfied";
            return false;
        }

        for (std::size_t index = 0; index < cir.size(); ++index)
        {
            const InstRef ref = InstRef::make(static_cast<uint32_t>(index));
            const Inst::Tag tag = cir.tag(ref);
            const uint64_t data = cir.data_of(ref);
            const uint32_t first = static_cast<uint32_t>(data);
            const uint32_t second = static_cast<uint32_t>(data >> 32);

            switch (tag)
            {
            case Inst::Tag::string_literal:
            case Inst::Tag::symbol:
                if (!valid_string(cir, first))
                {
                    error = instruction_error(index, "has an invalid string offset");
                    return false;
                }
                break;

            case Inst::Tag::param:
            case Inst::Tag::alloca:
                if (!valid_extra_range(cir, first, 2) ||
                    !valid_string(cir, cir.extra[first]) ||
                    !valid_string(cir, cir.extra[first + 1]))
                {
                    error = instruction_error(index, "has invalid binding metadata");
                    return false;
                }
                break;

            case Inst::Tag::function:
                if (!valid_extra_range(cir, first,
                                       static_cast<uint64_t>(second) + 3))
                {
                    error = instruction_error(index, "has an invalid function payload");
                    return false;
                }
                if (!valid_string(cir, cir.extra[first]) ||
                    !valid_string(cir, cir.extra[first + 1]) ||
                    !valid_ref(cir, cir.extra[first + 2]))
                {
                    error = instruction_error(index, "has invalid function metadata");
                    return false;
                }
                for (uint32_t param = 0; param < second; ++param)
                {
                    if (!valid_ref(cir, cir.extra[first + 3 + param]))
                    {
                        error = instruction_error(index, "references an invalid parameter");
                        return false;
                    }
                }
                break;

            case Inst::Tag::block:
            case Inst::Tag::loop:
                if (!valid_extra_range(cir, first, second))
                {
                    error = instruction_error(index, "has an invalid block payload");
                    return false;
                }
                for (uint32_t item = 0; item < second; ++item)
                {
                    if (!valid_ref(cir, cir.extra[first + item]))
                    {
                        error = instruction_error(index, "contains an invalid instruction reference");
                        return false;
                    }
                }
                break;

            case Inst::Tag::call:
                if (!valid_extra_range(cir, first,
                                       static_cast<uint64_t>(second) + 1))
                {
                    error = instruction_error(index, "has an invalid call payload");
                    return false;
                }
                for (uint32_t item = 0; item <= second; ++item)
                {
                    if (!valid_ref(cir, cir.extra[first + item]))
                    {
                        error = instruction_error(index, "contains an invalid call reference");
                        return false;
                    }
                }
                break;

            case Inst::Tag::condbr:
                if (!valid_extra_range(cir, first, 3) ||
                    !valid_ref(cir, cir.extra[first]) ||
                    !valid_ref(cir, cir.extra[first + 1]) ||
                    !valid_ref(cir, cir.extra[first + 2]))
                {
                    error = instruction_error(index, "has invalid conditional branch operands");
                    return false;
                }
                break;

            case Inst::Tag::store:
                if (!valid_ref(cir, first) || !valid_ref(cir, second))
                {
                    error = instruction_error(index, "has invalid store operands");
                    return false;
                }
                break;

            case Inst::Tag::load:
            case Inst::Tag::addr_of:
            case Inst::Tag::deref:
            case Inst::Tag::neg:
            case Inst::Tag::not_:
            case Inst::Tag::bit_not:
                if (!valid_ref(cir, first))
                {
                    error = instruction_error(index, "references an invalid operand");
                    return false;
                }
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
            case Inst::Tag::index:
                if (!valid_ref(cir, first) || !valid_ref(cir, second))
                {
                    error = instruction_error(index, "has invalid operands");
                    return false;
                }
                break;

            case Inst::Tag::field_access:
                if (!valid_ref(cir, first))
                {
                    error = instruction_error(index, "has an invalid base reference");
                    return false;
                }
                break;

            case Inst::Tag::aggregate_init:
                if (!valid_extra_range(cir, first, second))
                {
                    error = instruction_error(index, "has an invalid aggregate payload");
                    return false;
                }
                for (uint32_t item = 0; item < second; ++item)
                {
                    if (!valid_ref(cir, cir.extra[first + item]))
                    {
                        error = instruction_error(index, "contains an invalid aggregate reference");
                        return false;
                    }
                }
                break;

            case Inst::Tag::br:
                if (!valid_ref(cir, first))
                {
                    error = instruction_error(index, "references an invalid branch target");
                    return false;
                }
                break;

            case Inst::Tag::ret:
                if (first != UINT32_MAX && !valid_ref(cir, first))
                {
                    error = instruction_error(index, "references an invalid return value");
                    return false;
                }
                break;

            case Inst::Tag::int_literal:
            case Inst::Tag::float_literal:
            case Inst::Tag::bool_literal:
            case Inst::Tag::char_literal:
            case Inst::Tag::null_literal:
                break;

            case Inst::Tag::invalid:
                error = instruction_error(index, "has the invalid tag");
                return false;
            }
        }

        if (cir.source_file_name_offset != 0 &&
            !valid_string(cir, cir.source_file_name_offset))
        {
            error = "CIR source file name is invalid";
            return false;
        }
        for (std::size_t index = 0; index < cir.size(); ++index)
        {
            const auto loc = cir.get_src(static_cast<uint32_t>(index));
            if (loc && loc->is_unneeded())
            {
                error = "CIR source-location table contains an invalid entry";
                return false;
            }
        }
        return true;
    }

} // namespace cora::cir
