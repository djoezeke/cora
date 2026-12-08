#include <Cora/AIR/Inst.h>

namespace cora::air
{

    const char *Inst::tag_name(Tag tag) noexcept
    {
        switch (tag)
        {
        case Tag::int_literal:
            return "int_literal";
        case Tag::float_literal:
            return "float_literal";
        case Tag::bool_literal:
            return "bool_literal";
        case Tag::string_literal:
            return "string_literal";
        case Tag::constant:
            return "constant";

        case Tag::local:
            return "local";
        case Tag::load:
            return "load";
        case Tag::store:
            return "store";
        case Tag::place_proj:
            return "place_proj";

        case Tag::borrow_shared:
            return "borrow_shared";
        case Tag::borrow_unique:
            return "borrow_unique";
        case Tag::loan:
            return "loan";
        case Tag::region_live:
            return "region_live";

        case Tag::add_safe:
            return "add_safe";
        case Tag::add_wrap:
            return "add_wrap";
        case Tag::add_sat:
            return "add_sat";
        case Tag::add:
            return "add";
        case Tag::sub_safe:
            return "sub_safe";
        case Tag::sub_wrap:
            return "sub_wrap";
        case Tag::sub_sat:
            return "sub_sat";
        case Tag::sub:
            return "sub";
        case Tag::mul_safe:
            return "mul_safe";
        case Tag::mul_wrap:
            return "mul_wrap";
        case Tag::mul_sat:
            return "mul_sat";
        case Tag::mul:
            return "mul";
        case Tag::div:
            return "div";
        case Tag::rem:
            return "rem";

        case Tag::bit_and:
            return "bit_and";
        case Tag::bit_or:
            return "bit_or";
        case Tag::bit_xor:
            return "bit_xor";
        case Tag::shl:
            return "shl";
        case Tag::shr:
            return "shr";

        case Tag::eq:
            return "eq";
        case Tag::neq:
            return "neq";
        case Tag::lt:
            return "lt";
        case Tag::lte:
            return "lte";
        case Tag::gt:
            return "gt";
        case Tag::gte:
            return "gte";

        case Tag::neg:
            return "neg";
        case Tag::not_:
            return "not";
        case Tag::cast:
            return "cast";

        case Tag::call:
            return "call";
        case Tag::aggregate_init:
            return "aggregate_init";
        case Tag::extract_field:
            return "extract_field";
        case Tag::len:
            return "len";

        case Tag::invalid:
            return "invalid";
        }
        return "unknown";
    }

} // namespace cora::air