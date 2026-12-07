#ifndef CORA_CIR_BUILDER_H
#define CORA_CIR_BUILDER_H

#include <Cora/CIR/CIR.h>

#include <cstdint>
#include <string>
#include <vector>

namespace cora::cir
{

class Builder {
using InstRef = Inst::Ref;
using InstTag = Inst::Tag;

public:
    CIR cir;

    // Literals -----------------------------------------------------------
    InstRef int_lit   (int64_t v)  { return cir.push(InstTag::int_literal,   int_bits(v)); }
    InstRef float_lit (double v)   { return cir.push(InstTag::float_literal, float_bits(v)); }
    InstRef bool_lit  (bool v)     { return cir.push(InstTag::bool_literal,  v ? 1u : 0u); }

    InstRef string_lit(std::string_view s) {
        uint32_t start = (uint32_t)cir.bytes.size();
        cir.bytes.insert(cir.bytes.end(), s.begin(), s.end());
        return cir.push(InstTag::string_literal, pack_str(start, (uint32_t)s.size()));
    }

    // Unary / binary -----------------------------------------------------
    InstRef unary (InstTag op, InstRef a)       { return cir.push(op, uint64_t(a)); }
    InstRef binary(InstTag op, InstRef a, InstRef b) { return cir.push(op, pack_pair(a, b)); }

    // Memory -------------------------------------------------------------
    InstRef alloc(InstRef elem_type)          { return cir.push(InstTag::alloc, uint64_t(elem_type)); }
    InstRef load (InstRef ptr)                { return cir.push(InstTag::load,  uint64_t(ptr)); }
    InstRef store(InstRef ptr, InstRef value) { return cir.push(InstTag::store, pack_pair(ptr, value)); }

    // Control flow -------------------------------------------------------
    InstRef br (InstRef target) { return cir.push(InstTag::br,  uint64_t(target)); }
    InstRef ret(InstRef value)  { return cir.push(InstTag::ret, uint64_t(value)); }

    InstRef condbr(InstRef cond, InstRef then_bb, InstRef else_bb) {
        uint32_t ei = (uint32_t)cir.extra.size();
        cir.extra.push_back(cond);
        cir.extra.push_back(then_bb);
        cir.extra.push_back(else_bb);
        return cir.push(InstTag::condbr, pack_extra(ei));
    }

    InstRef block(std::span<const InstRef> body) {
        uint32_t ei = (uint32_t)cir.extra.size();
        cir.extra.push_back((uint32_t)body.size());
        for (auto r : body) cir.extra.push_back(r);
        return cir.push(InstTag::block, pack_extra(ei));
    }

    InstRef loop(std::span<const InstRef> body) {
        uint32_t ei = (uint32_t)cir.extra.size();
        cir.extra.push_back((uint32_t)body.size());
        for (auto r : body) cir.extra.push_back(r);
        return cir.push(InstTag::loop, pack_extra(ei));
    }

    // Calls --------------------------------------------------------------
    InstRef call(InstRef callee, std::span<const InstRef> args) {
        uint32_t ei = (uint32_t)cir.extra.size();
        cir.extra.push_back((uint32_t)args.size());
        for (auto r : args) cir.extra.push_back(r);
        return cir.push(InstTag::call, pack_extra(ei, callee));
    }

    // Declarations -------------------------------------------------------
    InstRef param(std::string_view name, InstRef type) {
        uint32_t name_start = (uint32_t)cir.bytes.size();
        cir.bytes.insert(cir.bytes.end(), name.begin(), name.end());

        uint32_t ei = (uint32_t)cir.extra.size();
        cir.extra.push_back(name_start);
        cir.extra.push_back((uint32_t)name.size());
        cir.extra.push_back(type);

        return cir.push(InstTag::param, pack_extra(ei));
    }

    InstRef func_decl(std::string_view name, InstRef ret_type, std::span<const InstRef> params) {
        uint32_t name_start = (uint32_t)cir.bytes.size();
        cir.bytes.insert(cir.bytes.end(), name.begin(), name.end());

        uint32_t ei = (uint32_t)cir.extra.size();
        cir.extra.push_back(name_start);
        cir.extra.push_back((uint32_t)name.size());
        cir.extra.push_back(ret_type);
        cir.extra.push_back((uint32_t)params.size());
        for (auto p : params) cir.extra.push_back(p);

        return cir.push(InstTag::func_decl, pack_extra(ei));
    }

    // Types --------------------------------------------------------------
    InstRef ptr_type(InstRef elem, uint32_t flags = 0) {
        return cir.push(InstTag::ptr_type, (uint64_t(flags) << 32) | uint64_t(elem));
    }
};

} // namespace cora::cir

#endif // CORA_CIR_BUILDER_H
