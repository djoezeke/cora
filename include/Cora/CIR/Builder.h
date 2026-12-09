#ifndef CORA_CIR_BUILDER_H
#define CORA_CIR_BUILDER_H

#include <Cora/CIR/CIR.h>

#include <span>
#include <string_view>

namespace cora::cir
{

    struct StructFieldDef
    {
        std::string_view name;
        std::string_view type;
    };

    class Builder
    {
    public:
        explicit Builder(CIR &cir) : cir_(cir) {}

        // ---- literals ------------------------------------------------------------
        InstRef int_lit(int64_t value, LazySrcLoc src = LazySrcLoc::unneeded());
        InstRef float_lit(double value, LazySrcLoc src = LazySrcLoc::unneeded());
        InstRef string_lit(std::string_view s, LazySrcLoc src = LazySrcLoc::unneeded());
        InstRef bool_lit(bool value, LazySrcLoc src = LazySrcLoc::unneeded());
        InstRef char_lit(uint32_t value, LazySrcLoc src = LazySrcLoc::unneeded());
        InstRef null_lit(LazySrcLoc src = LazySrcLoc::unneeded());

        // ---- operations ----------------------------------------------------------
        InstRef bin_op(Inst::Tag op, InstRef lhs, InstRef rhs,
                       LazySrcLoc src = LazySrcLoc::unneeded());
        InstRef unary_op(Inst::Tag op, InstRef value,
                         LazySrcLoc src = LazySrcLoc::unneeded());
        InstRef symbol(std::string_view name,
                       LazySrcLoc src = LazySrcLoc::unneeded());
        InstRef symbol_ref(std::string_view name, uint32_t symbol_id,
                           LazySrcLoc src = LazySrcLoc::unneeded());
        InstRef param(std::string_view name, std::string_view type,
                      LazySrcLoc src = LazySrcLoc::unneeded());
        InstRef alloca_slot(std::string_view name, std::string_view type,
                            LazySrcLoc src = LazySrcLoc::unneeded());
        InstRef store(InstRef place, InstRef value,
                      LazySrcLoc src = LazySrcLoc::unneeded());
        InstRef load(InstRef place, LazySrcLoc src = LazySrcLoc::unneeded());
        InstRef function(std::string_view name, std::string_view return_type,
                         std::span<const InstRef> params, InstRef body,
                         LazySrcLoc src = LazySrcLoc::unneeded());

        InstRef call(InstRef callee, std::span<const InstRef> args,
                     LazySrcLoc src = LazySrcLoc::unneeded());

        InstRef block(std::span<const InstRef> body,
                      LazySrcLoc src = LazySrcLoc::unneeded());

        InstRef loop(std::span<const InstRef> body,
                     LazySrcLoc src = LazySrcLoc::unneeded());

        InstRef condbr(InstRef cond, InstRef then_block, InstRef else_block,
                       LazySrcLoc src = LazySrcLoc::unneeded());

        InstRef br(InstRef target, LazySrcLoc src = LazySrcLoc::unneeded());

        /// A branch whose target is patched later. Used to lower break and
        /// continue before the loop exit/header instruction exists.
        InstRef br_forward(LazySrcLoc src = LazySrcLoc::unneeded());

        InstRef ret(InstRef value, LazySrcLoc src = LazySrcLoc::unneeded());

        // ---- aggregates / projections -------------------------------------------
        InstRef aggregate_init(std::span<const InstRef> elements,
                               LazySrcLoc src = LazySrcLoc::unneeded());
        InstRef field_access(InstRef base, uint32_t field_index,
                             LazySrcLoc src = LazySrcLoc::unneeded());
        InstRef index(InstRef base, InstRef index,
                      LazySrcLoc src = LazySrcLoc::unneeded());
        InstRef len(InstRef value, LazySrcLoc src = LazySrcLoc::unneeded());
        InstRef cast(InstRef value, uint32_t type_id,
                     LazySrcLoc src = LazySrcLoc::unneeded());
        InstRef struct_type(std::string_view name,
                            std::span<const StructFieldDef> fields,
                            LazySrcLoc src = LazySrcLoc::unneeded());

        // ---- forward references -------------------------------------------------
        InstRef placeholder(LazySrcLoc src = LazySrcLoc::unneeded());
        InstRef patch(InstRef ref, Inst::Tag tag, Inst::Data data,
                      LazySrcLoc src = LazySrcLoc::unneeded());

    private:
        CIR &cir_;
    };

} // namespace cora::cir

#endif // CORA_CIR_BUILDER_H
