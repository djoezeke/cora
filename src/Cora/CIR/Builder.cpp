/**
 * @file Builder.cpp
 * @brief Implements the `Builder` emission facade.
 *
 * Every method forwards to `CIR::push_with_src` after encoding its operands.
 * The helpers below pack two 32-bit references and centralize the forwarding
 * so emission stays allocation-free once capacity is reserved.
 */

#include <Cora/CIR/Builder.h>

#include <cstring>
#include <limits>
#include <stdexcept>

namespace cora::cir
{

    namespace
    {
        /**
         * @brief Packs two instruction references into one 64-bit payload.
         *
         * @param[in] lhs Low 32-bit reference.
         * @param[in] rhs High 32-bit reference.
         * @return Packed payload with `lhs` in the low word.
         */
        uint64_t pack(InstRef lhs, InstRef rhs) noexcept
        {
            return (static_cast<uint64_t>(rhs.index) << 32) | lhs.index;
        }

        /**
         * @brief Appends an instruction with an explicit source location.
         *
         * @param[in,out] cir Destination representation.
         * @param[in] tag Opcode to emit.
         * @param[in] data Opcode-specific payload.
         * @param[in] src Lazy source location.
         * @return Reference to the emitted instruction.
         */
        InstRef push_with_src(CIR &cir, Inst::Tag tag, Inst::Data data,
                              LazySrcLoc src)
        {
            return cir.push_with_src(tag, data, src);
        }
    } // namespace

    InstRef Builder::int_lit(int64_t value, LazySrcLoc src)
    {
        return push_with_src(cir_, Inst::Tag::int_literal,
                             static_cast<uint64_t>(value), src);
    }

    InstRef Builder::float_lit(double value, LazySrcLoc src)
    {
        uint64_t bits = 0;
        static_assert(sizeof(bits) == sizeof(value));
        std::memcpy(&bits, &value, sizeof(bits));
        return push_with_src(cir_, Inst::Tag::float_literal, bits, src);
    }

    InstRef Builder::string_lit(std::string_view value, LazySrcLoc src)
    {
        return push_with_src(cir_, Inst::Tag::string_literal,
                             cir_.intern_string(value), src);
    }

    InstRef Builder::bool_lit(bool value, LazySrcLoc src)
    {
        return push_with_src(cir_, Inst::Tag::bool_literal, value ? 1 : 0, src);
    }

    InstRef Builder::char_lit(uint32_t value, LazySrcLoc src)
    {
        return push_with_src(cir_, Inst::Tag::char_literal, value, src);
    }

    InstRef Builder::null_lit(LazySrcLoc src)
    {
        return push_with_src(cir_, Inst::Tag::null_literal, 0, src);
    }

    InstRef Builder::bin_op(Inst::Tag op, InstRef lhs, InstRef rhs,
                            LazySrcLoc src)
    {
        if (!lhs.valid() || !rhs.valid())
        {
            throw std::invalid_argument("binary CIR operation requires valid operands");
        }
        return push_with_src(cir_, op, pack(lhs, rhs), src);
    }

    InstRef Builder::unary_op(Inst::Tag op, InstRef value, LazySrcLoc src)
    {
        if (!value.valid())
        {
            throw std::invalid_argument("unary CIR operation requires a valid operand");
        }
        return push_with_src(cir_, op, value.index, src);
    }

    InstRef Builder::symbol(std::string_view name, LazySrcLoc src)
    {
        return push_with_src(cir_, Inst::Tag::symbol, cir_.intern_string(name),
                             src);
    }

    InstRef Builder::symbol_ref(std::string_view name, uint32_t symbol_id,
                                LazySrcLoc src)
    {
        const uint32_t start = cir_.extra_append(
            {cir_.intern_string(name), symbol_id});
        return push_with_src(cir_, Inst::Tag::symbol_ref, start, src);
    }

    InstRef Builder::param(std::string_view name, std::string_view type,
                           LazySrcLoc src)
    {
        const uint32_t payload =
            cir_.extra_append({cir_.intern_string(name), cir_.intern_string(type)});
        return push_with_src(cir_, Inst::Tag::param, payload, src);
    }

    InstRef Builder::alloca_slot(std::string_view name, std::string_view type,
                                 LazySrcLoc src)
    {
        const uint32_t payload =
            cir_.extra_append({cir_.intern_string(name), cir_.intern_string(type)});
        return push_with_src(cir_, Inst::Tag::alloca, payload, src);
    }

    InstRef Builder::store(InstRef place, InstRef value, LazySrcLoc src)
    {
        if (!place.valid() || !value.valid())
        {
            throw std::invalid_argument("CIR store requires valid operands");
        }
        return push_with_src(cir_, Inst::Tag::store, pack(place, value), src);
    }

    InstRef Builder::load(InstRef place, LazySrcLoc src)
    {
        if (!place.valid())
        {
            throw std::invalid_argument("CIR load requires a valid place");
        }
        return push_with_src(cir_, Inst::Tag::load, place.index, src);
    }

    InstRef Builder::function(std::string_view name, std::string_view return_type,
                              std::span<const InstRef> params, InstRef body,
                              LazySrcLoc src)
    {
        if (!body.valid() || params.size() > std::numeric_limits<uint32_t>::max())
        {
            throw std::invalid_argument("CIR function has invalid body or parameter count");
        }
        const uint32_t start = cir_.extra_append(
            {cir_.intern_string(name), cir_.intern_string(return_type), body.index});
        for (InstRef param_ref : params)
        {
            if (!param_ref.valid())
            {
                throw std::invalid_argument("CIR function has an invalid parameter");
            }
            cir_.extra_append(param_ref.index);
        }
        const uint64_t data =
            (static_cast<uint64_t>(params.size()) << 32) | start;
        return push_with_src(cir_, Inst::Tag::function, data, src);
    }

    InstRef Builder::call(InstRef callee, std::span<const InstRef> args,
                          LazySrcLoc src)
    {
        if (!callee.valid() || args.size() > std::numeric_limits<uint32_t>::max())
        {
            throw std::invalid_argument("CIR call has invalid callee or argument count");
        }
        const uint32_t start = cir_.extra_append(callee.index);
        for (InstRef arg : args)
        {
            if (!arg.valid())
            {
                throw std::invalid_argument("CIR call has an invalid argument");
            }
            cir_.extra_append(arg.index);
        }
        const uint64_t data =
            (static_cast<uint64_t>(args.size()) << 32) | start;
        return push_with_src(cir_, Inst::Tag::call, data, src);
    }

    InstRef Builder::block(std::span<const InstRef> body, LazySrcLoc src)
    {
        if (body.size() > std::numeric_limits<uint32_t>::max())
        {
            throw std::length_error("CIR block exceeds the instruction limit");
        }
        const uint32_t start = cir_.extra_size();
        for (InstRef inst : body)
        {
            if (!inst.valid())
            {
                throw std::invalid_argument("CIR block contains an invalid instruction");
            }
            cir_.extra_append(inst.index);
        }
        const uint64_t data =
            (static_cast<uint64_t>(body.size()) << 32) | start;
        return push_with_src(cir_, Inst::Tag::block, data, src);
    }

    InstRef Builder::loop(std::span<const InstRef> body, LazySrcLoc src)
    {
        if (body.size() > std::numeric_limits<uint32_t>::max())
        {
            throw std::length_error("CIR loop exceeds the instruction limit");
        }
        const uint32_t start = cir_.extra_size();
        for (InstRef inst : body)
        {
            if (!inst.valid())
            {
                throw std::invalid_argument("CIR loop contains an invalid instruction");
            }
            cir_.extra_append(inst.index);
        }
        const uint64_t data =
            (static_cast<uint64_t>(body.size()) << 32) | start;
        return push_with_src(cir_, Inst::Tag::loop, data, src);
    }

    InstRef Builder::condbr(InstRef cond, InstRef then_block, InstRef else_block,
                            LazySrcLoc src)
    {
        if (!cond.valid() || !then_block.valid() || !else_block.valid())
        {
            throw std::invalid_argument("CIR conditional branch has invalid operands");
        }
        const uint32_t start = cir_.extra_append(
            {cond.index, then_block.index, else_block.index});
        return push_with_src(cir_, Inst::Tag::condbr, start, src);
    }

    InstRef Builder::ret(InstRef value, LazySrcLoc src)
    {
        return push_with_src(cir_, Inst::Tag::ret, value.index, src);
    }

    InstRef Builder::br(InstRef target, LazySrcLoc src)
    {
        if (!target.valid())
        {
            throw std::invalid_argument("CIR branch requires a valid target");
        }
        return push_with_src(cir_, Inst::Tag::br, target.index, src);
    }

    InstRef Builder::br_forward(LazySrcLoc src)
    {
        return push_with_src(cir_, Inst::Tag::br, UINT32_MAX, src);
    }

    InstRef Builder::aggregate_init(std::span<const InstRef> elements,
                                    LazySrcLoc src)
    {
        if (elements.size() > std::numeric_limits<uint32_t>::max())
        {
            throw std::length_error("CIR aggregate exceeds the element limit");
        }
        const uint32_t start = cir_.extra_size();
        for (InstRef element : elements)
        {
            if (!element.valid())
            {
                throw std::invalid_argument(
                    "CIR aggregate contains an invalid element");
            }
            cir_.extra_append(element.index);
        }
        const uint64_t data =
            (static_cast<uint64_t>(elements.size()) << 32) | start;
        return push_with_src(cir_, Inst::Tag::aggregate_init, data, src);
    }

    InstRef Builder::field_access(InstRef base, uint32_t field_index,
                                  LazySrcLoc src)
    {
        if (!base.valid())
        {
            throw std::invalid_argument("CIR field access requires a valid base");
        }
        const uint64_t data =
            (static_cast<uint64_t>(field_index) << 32) | base.index;
        return push_with_src(cir_, Inst::Tag::field_access, data, src);
    }

    InstRef Builder::index(InstRef base, InstRef index, LazySrcLoc src)
    {
        if (!base.valid() || !index.valid())
        {
            throw std::invalid_argument("CIR index requires valid operands");
        }
        return push_with_src(cir_, Inst::Tag::index, pack(base, index), src);
    }

    InstRef Builder::len(InstRef value, LazySrcLoc src)
    {
        if (!value.valid())
        {
            throw std::invalid_argument("CIR len requires a valid value");
        }
        return push_with_src(cir_, Inst::Tag::len, value.index, src);
    }

    InstRef Builder::cast(InstRef value, uint32_t type_id, LazySrcLoc src)
    {
        if (!value.valid())
        {
            throw std::invalid_argument("CIR cast requires a valid value");
        }
        const uint32_t start = cir_.extra_append({value.index, type_id});
        return push_with_src(cir_, Inst::Tag::cast, start, src);
    }

    InstRef Builder::struct_type(std::string_view name,
                                 std::span<const StructFieldDef> fields,
                                 LazySrcLoc src)
    {
        if (fields.size() > std::numeric_limits<uint32_t>::max())
        {
            throw std::length_error("CIR struct exceeds the field limit");
        }
        const uint32_t start = cir_.extra_append(
            {cir_.intern_string(name), static_cast<uint32_t>(fields.size())});
        for (const StructFieldDef &field : fields)
        {
            cir_.extra_append({cir_.intern_string(field.name),
                               cir_.intern_string(field.type)});
        }
        return push_with_src(cir_, Inst::Tag::struct_type, start, src);
    }

    InstRef Builder::placeholder(LazySrcLoc src)
    {
        return push_with_src(cir_, Inst::Tag::invalid, 0, src);
    }

    InstRef Builder::patch(InstRef ref, Inst::Tag tag, Inst::Data data,
                           LazySrcLoc src)
    {
        cir_.patch_with_src(ref, tag, data, src);
        return ref;
    }

} // namespace cora::cir
