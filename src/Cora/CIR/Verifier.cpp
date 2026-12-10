/**
 * @file Verifier.cpp
 * @brief Implements structural, typed-operand, and CFG validation for CIR.
 *
 * Helpers in the anonymous namespace answer small structural questions about
 * strings, payload ranges, references, and type compatibility. The main
 * verifier walks instructions once, then checks optional typed metadata and
 * finally delegates block/terminator reachability to `CIR::validate_cfg`.
 */

#include <Cora/CIR/Verifier.h>

#include <functional>
#include <sstream>
#include <unordered_set>

namespace cora::cir
{
    namespace
    {
        /**
         * @brief Returns true when `offset` starts a null-terminated string.
         *
         * @param[in] cir Representation being verified.
         * @param[in] offset Offset into the string pool.
         * @return True when a terminator occurs before the pool ends.
         */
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

        /**
         * @brief Returns true when `[start, start + count)` fits in `extra`.
         *
         * @param[in] cir Representation being verified.
         * @param[in] start First payload index.
         * @param[in] count Number of payload words required.
         * @return True when the range is fully contained.
         */
        [[nodiscard]] bool valid_extra_range(const CIR &cir, uint32_t start,
                                             uint64_t count)
        {
            return start <= cir.extra.size() &&
                   count <= cir.extra.size() - start;
        }

        /**
         * @brief Returns true when `index` names an existing instruction.
         *
         * @param[in] cir Representation being verified.
         * @param[in] index Candidate instruction index.
         * @return True when the index is in range.
         */
        [[nodiscard]] bool valid_ref(const CIR &cir, uint32_t index)
        {
            return cir.valid_ref(InstRef::make(index));
        }

        /**
         * @brief Formats a verifier failure for one instruction.
         *
         * @param[in] index Instruction index.
         * @param[in] reason Human-readable failure reason.
         * @return Message of the form `instruction N reason`.
         */
        [[nodiscard]] std::string instruction_error(std::size_t index,
                                                    const char *reason)
        {
            std::ostringstream message;
            message << "instruction " << index << ' ' << reason;
            return message.str();
        }

        /**
         * @brief Returns true when a type carries no usable information.
         *
         * @param[in] info Type description.
         * @return True for invalid, error, and unknown kinds.
         */
        [[nodiscard]] bool is_unknown_type(const TypeInfo &info) noexcept
        {
            return info.kind == TypeKind::Invalid || info.kind == TypeKind::Error ||
                   info.kind == TypeKind::Unknown;
        }

        /**
         * @brief Returns true when a type supports numeric arithmetic.
         *
         * @param[in] info Type description.
         * @return True for integer, unsigned, floating, and character types.
         */
        [[nodiscard]] bool is_numeric(const TypeInfo &info) noexcept
        {
            return info.kind == TypeKind::Int || info.kind == TypeKind::UInt ||
                   info.kind == TypeKind::Float || info.kind == TypeKind::Char;
        }

        /**
         * @brief Returns true when a type supports integer operations.
         *
         * @param[in] info Type description.
         * @return True for signed, unsigned, and character types.
         */
        [[nodiscard]] bool is_integer(const TypeInfo &info) noexcept
        {
            return info.kind == TypeKind::Int || info.kind == TypeKind::UInt ||
                   info.kind == TypeKind::Char;
        }

        /**
         * @brief Returns true when a type is the boolean type.
         *
         * @param[in] info Type description.
         * @return True for `TypeKind::Bool`.
         */
        [[nodiscard]] bool is_bool(const TypeInfo &info) noexcept
        {
            return info.kind == TypeKind::Bool;
        }

        /**
         * @brief Returns true when a type is a pointer type.
         *
         * @param[in] info Type description.
         * @return True for `TypeKind::Pointer`.
         */
        [[nodiscard]] bool is_pointer(const TypeInfo &info) noexcept
        {
            return info.kind == TypeKind::Pointer;
        }

        /**
         * @brief Compares two types, treating unknown types as compatible.
         *
         * @param[in] lhs Left type.
         * @param[in] rhs Right type.
         * @return True when either type is unknown or both types are equal.
         */
        [[nodiscard]] bool same_or_unknown(const TypeInfo &lhs,
                                           const TypeInfo &rhs) noexcept
        {
            if (is_unknown_type(lhs) || is_unknown_type(rhs))
            {
                return true;
            }
            return lhs == rhs;
        }

        /**
         * @brief Returns true when a tag denotes a block or loop.
         *
         * @param[in] tag CIR opcode.
         * @return True for `block` and `loop`.
         */
        [[nodiscard]] bool is_block_tag(Inst::Tag tag) noexcept
        {
            return tag == Inst::Tag::block || tag == Inst::Tag::loop;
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

        const bool typed = !cir.value_info.empty();
        for (std::size_t index = 0; index < cir.size(); ++index)
        {
            const InstRef ref = InstRef::make(static_cast<uint32_t>(index));
            const Inst::Tag tag = cir.tag(ref);
            const uint64_t data = cir.data_of(ref);
            const uint32_t first = static_cast<uint32_t>(data);
            const uint32_t second = static_cast<uint32_t>(data >> 32);
            const ValueInfo info = cir.value_info_of(ref);
            const TypeInfo &result_type = cir.type_info(info.type);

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

            case Inst::Tag::symbol_ref:
                if (!valid_extra_range(cir, first, 2) ||
                    !valid_string(cir, cir.extra[first]))
                {
                    error = instruction_error(index,
                                              "has invalid symbol metadata");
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
                if (!is_block_tag(cir.tag(InstRef::make(cir.extra[first + 2]))))
                {
                    error = instruction_error(index, "has a body that is not a block");
                    return false;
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
            case Inst::Tag::len:
                if (!valid_ref(cir, first))
                {
                    error = instruction_error(index, "references an invalid operand");
                    return false;
                }
                break;

            case Inst::Tag::cast:
                if (!valid_extra_range(cir, first, 2) ||
                    !valid_ref(cir, cir.extra[first]) ||
                    cir.extra[first + 1] >= cir.type_table.size())
                {
                    error = instruction_error(index, "has invalid cast metadata");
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

            case Inst::Tag::struct_type:
            {
                if (!valid_extra_range(cir, first, 2) ||
                    !valid_string(cir, cir.extra[first]))
                {
                    error = instruction_error(index, "has invalid struct metadata");
                    return false;
                }
                const uint32_t field_count =
                    first + 1 < cir.extra.size() ? cir.extra[first + 1] : 0;
                if (!valid_extra_range(cir, first,
                                       static_cast<uint64_t>(field_count) * 2 +
                                           2))
                {
                    error = instruction_error(index, "has invalid struct metadata");
                    return false;
                }
                for (uint32_t field = 0; field < field_count; ++field)
                {
                    if (!valid_string(cir, cir.extra[first + 2 + field * 2]) ||
                        !valid_string(cir, cir.extra[first + 3 + field * 2]))
                    {
                        error = instruction_error(index, "has an invalid struct field");
                        return false;
                    }
                }
                break;
            }

            case Inst::Tag::br:
                if (!valid_ref(cir, first) ||
                    !is_block_tag(cir.tag(InstRef::make(first))))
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

            if (!typed)
            {
                continue;
            }

            auto operand_type = [&](uint32_t operand) -> const TypeInfo &
            {
                return cir.type_info(cir.value_info_of(InstRef::make(operand)).type);
            };

            switch (tag)
            {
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
            {
                const TypeInfo &lhs = operand_type(first);
                const TypeInfo &rhs = operand_type(second);
                if (!same_or_unknown(lhs, rhs))
                {
                    error = instruction_error(index, "has mismatched operand types");
                    return false;
                }
                if (tag != Inst::Tag::shl && tag != Inst::Tag::shr &&
                    !is_numeric(lhs) && !is_unknown_type(lhs))
                {
                    error = instruction_error(index, "has non-numeric operands");
                    return false;
                }
                if ((tag == Inst::Tag::shl || tag == Inst::Tag::shr) &&
                    !is_integer(rhs) && !is_unknown_type(rhs))
                {
                    error = instruction_error(index, "has a non-integer shift amount");
                    return false;
                }
                if (!same_or_unknown(result_type, lhs))
                {
                    error = instruction_error(index, "has an inconsistent result type");
                    return false;
                }
                break;
            }

            case Inst::Tag::eq:
            case Inst::Tag::neq:
            case Inst::Tag::lt:
            case Inst::Tag::lte:
            case Inst::Tag::gt:
            case Inst::Tag::gte:
                if (!same_or_unknown(operand_type(first), operand_type(second)))
                {
                    error = instruction_error(index, "has mismatched comparison operands");
                    return false;
                }
                if (!is_bool(result_type) && !is_unknown_type(result_type))
                {
                    error = instruction_error(index, "has a non-boolean comparison result");
                    return false;
                }
                break;

            case Inst::Tag::and_:
            case Inst::Tag::or_:
                if ((!is_bool(operand_type(first)) &&
                     !is_unknown_type(operand_type(first))) ||
                    (!is_bool(operand_type(second)) &&
                     !is_unknown_type(operand_type(second))) ||
                    (!is_bool(result_type) && !is_unknown_type(result_type)))
                {
                    error = instruction_error(index, "has non-boolean logical operands");
                    return false;
                }
                break;

            case Inst::Tag::neg:
                if (!is_numeric(operand_type(first)) &&
                    !is_unknown_type(operand_type(first)))
                {
                    error = instruction_error(index, "has a non-numeric operand");
                    return false;
                }
                break;

            case Inst::Tag::not_:
                if (!is_bool(operand_type(first)) &&
                    !is_unknown_type(operand_type(first)))
                {
                    error = instruction_error(index, "has a non-boolean operand");
                    return false;
                }
                break;

            case Inst::Tag::bit_not:
                if (!is_integer(operand_type(first)) &&
                    !is_unknown_type(operand_type(first)))
                {
                    error = instruction_error(index, "has a non-integer operand");
                    return false;
                }
                break;

            case Inst::Tag::load:
            {
                const ValueInfo &place = cir.value_info_of(InstRef::make(first));
                if (!place.is_place && place.type != 0)
                {
                    error = instruction_error(index, "loads from a non-place value");
                    return false;
                }
                if (!same_or_unknown(result_type, operand_type(first)))
                {
                    error = instruction_error(index, "has an inconsistent load type");
                    return false;
                }
                break;
            }

            case Inst::Tag::store:
            {
                const ValueInfo &place = cir.value_info_of(InstRef::make(first));
                if (!place.is_place && place.type != 0)
                {
                    error = instruction_error(index, "stores into a non-place value");
                    return false;
                }
                if (!same_or_unknown(operand_type(first), operand_type(second)))
                {
                    error = instruction_error(index, "has mismatched store types");
                    return false;
                }
                break;
            }

            case Inst::Tag::addr_of:
            {
                const ValueInfo &place = cir.value_info_of(InstRef::make(first));
                if (!place.is_place && place.type != 0)
                {
                    error = instruction_error(index, "takes the address of a non-place value");
                    return false;
                }
                if (!is_pointer(result_type) && !is_unknown_type(result_type))
                {
                    error = instruction_error(index, "has a non-pointer address result");
                    return false;
                }
                if (is_pointer(result_type) &&
                    !same_or_unknown(operand_type(first),
                                     cir.type_info(result_type.element)))
                {
                    error = instruction_error(index, "has an inconsistent address type");
                    return false;
                }
                break;
            }

            case Inst::Tag::deref:
                if (!is_pointer(operand_type(first)) &&
                    !is_unknown_type(operand_type(first)))
                {
                    error = instruction_error(index, "dereferences a non-pointer value");
                    return false;
                }
                if (is_pointer(operand_type(first)) &&
                    !same_or_unknown(result_type,
                                     cir.type_info(operand_type(first).element)))
                {
                    error = instruction_error(index, "has an inconsistent dereference type");
                    return false;
                }
                if (!info.is_place && info.type != 0)
                {
                    error = instruction_error(index, "has a non-place dereference result");
                    return false;
                }
                break;

            case Inst::Tag::field_access:
            {
                const ValueInfo &base = cir.value_info_of(InstRef::make(first));
                if (!base.is_place && base.type != 0)
                {
                    error = instruction_error(index, "projects a field from a non-place value");
                    return false;
                }
                const TypeInfo &base_type = cir.type_info(base.type);
                if (base_type.kind != TypeKind::Struct &&
                    !is_unknown_type(base_type))
                {
                    error = instruction_error(index, "projects a field from a non-struct value");
                    return false;
                }
                if (base_type.kind == TypeKind::Struct)
                {
                    if (second >= base_type.fields.size())
                    {
                        error = instruction_error(index, "references an out-of-range field");
                        return false;
                    }
                    if (!same_or_unknown(result_type,
                                         cir.type_info(base_type.fields[second].type)))
                    {
                        error = instruction_error(index, "has an inconsistent field type");
                        return false;
                    }
                }
                if (!info.is_place && info.type != 0)
                {
                    error = instruction_error(index, "has a non-place field result");
                    return false;
                }
                break;
            }

            case Inst::Tag::index:
            {
                const ValueInfo &base = cir.value_info_of(InstRef::make(first));
                if (!base.is_place && base.type != 0)
                {
                    error = instruction_error(index, "indexes a non-place value");
                    return false;
                }
                const TypeInfo &base_type = cir.type_info(base.type);
                if ((base_type.kind == TypeKind::Array ||
                     base_type.kind == TypeKind::Slice ||
                     base_type.kind == TypeKind::Pointer) &&
                    !same_or_unknown(result_type,
                                     cir.type_info(base_type.element)))
                {
                    error = instruction_error(index, "has an inconsistent element type");
                    return false;
                }
                if (!is_integer(operand_type(second)) &&
                    !is_unknown_type(operand_type(second)))
                {
                    error = instruction_error(index, "has a non-integer index");
                    return false;
                }
                if (!info.is_place && info.type != 0)
                {
                    error = instruction_error(index, "has a non-place index result");
                    return false;
                }
                break;
            }

            case Inst::Tag::aggregate_init:
                if (result_type.kind == TypeKind::Array)
                {
                    if (result_type.length != 0 && result_type.length != second)
                    {
                        error = instruction_error(index, "has an inconsistent array length");
                        return false;
                    }
                    for (uint32_t item = 0; item < second; ++item)
                    {
                        if (!same_or_unknown(cir.type_info(result_type.element),
                                             operand_type(cir.extra[first + item])))
                        {
                            error = instruction_error(index, "has a mismatched array element");
                            return false;
                        }
                    }
                }
                else if (result_type.kind == TypeKind::Struct)
                {
                    if (second != result_type.fields.size())
                    {
                        error = instruction_error(index, "has an inconsistent struct field count");
                        return false;
                    }
                    for (uint32_t item = 0; item < second; ++item)
                    {
                        if (!same_or_unknown(
                                cir.type_info(result_type.fields[item].type),
                                operand_type(cir.extra[first + item])))
                        {
                            error = instruction_error(index, "has a mismatched struct field");
                            return false;
                        }
                    }
                }
                break;

            case Inst::Tag::call:
                if (is_pointer(operand_type(first)) &&
                    cir.type_info(operand_type(first).element).kind ==
                        TypeKind::Function)
                {
                    const TypeInfo &callee =
                        cir.type_info(operand_type(first).element);
                    if (callee.params.size() != second)
                    {
                        error = instruction_error(index, "has an inconsistent argument count");
                        return false;
                    }
                    for (uint32_t item = 0; item < second; ++item)
                    {
                        if (!same_or_unknown(
                                cir.type_info(callee.params[item]),
                                operand_type(cir.extra[first + 1 + item])))
                        {
                            error = instruction_error(index, "has a mismatched argument type");
                            return false;
                        }
                    }
                    if (!same_or_unknown(result_type,
                                         cir.type_info(callee.result)))
                    {
                        error = instruction_error(index, "has an inconsistent call result");
                        return false;
                    }
                }
                else if (operand_type(first).kind == TypeKind::Function)
                {
                    const TypeInfo &callee = operand_type(first);
                    if (callee.params.size() != second)
                    {
                        error = instruction_error(index, "has an inconsistent argument count");
                        return false;
                    }
                    for (uint32_t item = 0; item < second; ++item)
                    {
                        if (!same_or_unknown(
                                cir.type_info(callee.params[item]),
                                operand_type(cir.extra[first + 1 + item])))
                        {
                            error = instruction_error(index, "has a mismatched argument type");
                            return false;
                        }
                    }
                    if (!same_or_unknown(result_type,
                                         cir.type_info(callee.result)))
                    {
                        error = instruction_error(index, "has an inconsistent call result");
                        return false;
                    }
                }
                break;

            case Inst::Tag::condbr:
                if (!is_bool(operand_type(cir.extra[first])) &&
                    !is_unknown_type(operand_type(cir.extra[first])))
                {
                    error = instruction_error(index, "has a non-boolean condition");
                    return false;
                }
                break;

            case Inst::Tag::ret:
                if (first != UINT32_MAX && info.type != 0 &&
                    result_type.kind != TypeKind::Void &&
                    result_type.kind != TypeKind::Unknown)
                {
                    // The function-return pass performs the precise check.
                }
                break;

            case Inst::Tag::len:
                if (!is_integer(result_type) && !is_unknown_type(result_type))
                {
                    error = instruction_error(index, "has a non-integer length result");
                    return false;
                }
                break;

            case Inst::Tag::cast:
                if (cir.extra[first + 1] != info.type &&
                    !same_or_unknown(cir.type_info(cir.extra[first + 1]),
                                     result_type))
                {
                    error = instruction_error(index, "has an inconsistent cast type");
                    return false;
                }
                break;

            default:
                break;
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

        if (!cir.validate_cfg(&error))
        {
            return false;
        }

        if (!typed)
        {
            return true;
        }

        // Check that every function's return instructions agree with its
        // declared result type.
        for (std::size_t index = 0; index < cir.size(); ++index)
        {
            const InstRef function_ref =
                InstRef::make(static_cast<uint32_t>(index));
            if (cir.tag(function_ref) != Inst::Tag::function)
            {
                continue;
            }
            const ValueInfo info = cir.value_info_of(function_ref);
            const TypeInfo &function_type = cir.type_info(info.type);
            if (function_type.kind != TypeKind::Function)
            {
                continue;
            }
            const TypeInfo &return_type =
                cir.type_info(function_type.result);
            const uint64_t data = cir.data_of(function_ref);
            const uint32_t start = static_cast<uint32_t>(data);
            const uint32_t body = cir.extra[start + 2];

            std::unordered_set<uint32_t> visited;
            std::function<bool(uint32_t)> check_block =
                [&](uint32_t block_index) -> bool
            {
                if (block_index >= cir.size() ||
                    !is_block_tag(cir.tag(InstRef::make(block_index))))
                {
                    error = "function body is not a block";
                    return false;
                }
                if (!visited.insert(block_index).second)
                {
                    return true;
                }
                const uint64_t block_data =
                    cir.data_of(InstRef::make(block_index));
                const uint32_t block_start = static_cast<uint32_t>(block_data);
                const uint32_t block_count = static_cast<uint32_t>(block_data >> 32);
                for (uint32_t item = 0; item < block_count; ++item)
                {
                    const uint32_t child_index = cir.extra[block_start + item];
                    const InstRef child = InstRef::make(child_index);
                    switch (cir.tag(child))
                    {
                    case Inst::Tag::ret:
                    {
                        const uint64_t return_data = cir.data_of(child);
                        const uint32_t value = static_cast<uint32_t>(return_data);
                        if (return_type.kind == TypeKind::Void ||
                            return_type.kind == TypeKind::Unknown)
                        {
                            continue;
                        }
                        if (value == UINT32_MAX)
                        {
                            error = "return is missing a value";
                            return false;
                        }
                        const TypeInfo &value_type =
                            cir.type_info(cir.value_info_of(child).type == 0
                                              ? 0
                                              : cir.value_info_of(InstRef::make(value)).type);
                        if (!same_or_unknown(return_type, value_type))
                        {
                            error = "return value type does not match the function result";
                            return false;
                        }
                        break;
                    }
                    case Inst::Tag::block:
                    case Inst::Tag::loop:
                        if (!check_block(child_index))
                        {
                            return false;
                        }
                        break;
                    case Inst::Tag::condbr:
                    {
                        const uint32_t cond_start =
                            static_cast<uint32_t>(cir.data_of(child));
                        if (!check_block(cir.extra[cond_start + 1]) ||
                            !check_block(cir.extra[cond_start + 2]))
                        {
                            return false;
                        }
                        break;
                    }
                    case Inst::Tag::br:
                    {
                        const uint32_t target =
                            static_cast<uint32_t>(cir.data_of(child));
                        if (!check_block(target))
                        {
                            return false;
                        }
                        break;
                    }
                    default:
                        break;
                    }
                }
                return true;
            };

            if (!check_block(body))
            {
                return false;
            }
        }

        return true;
    }

} // namespace cora::cir
