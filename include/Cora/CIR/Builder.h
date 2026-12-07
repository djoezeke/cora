#ifndef CORA_CIR_BUILDER_H
#define CORA_CIR_BUILDER_H

#include <Cora/CIR/CIR.h>

#include <span>
#include <string_view>

namespace cora::cir
{

class Builder {
public:
    explicit Builder(CIR& cir) : cir_(cir) {}

    // ---- literals ------------------------------------------------------------
    InstRef int_lit(int64_t value, LazySrcLoc src = LazySrcLoc::unneeded());
    InstRef float_lit(double value, LazySrcLoc src = LazySrcLoc::unneeded());
    InstRef string_lit(std::string_view s, LazySrcLoc src = LazySrcLoc::unneeded());

    // ---- operations ----------------------------------------------------------
    InstRef bin_op(Inst::Tag op, InstRef lhs, InstRef rhs,
                   LazySrcLoc src = LazySrcLoc::unneeded());

    InstRef call(InstRef callee, std::span<const InstRef> args,
                 LazySrcLoc src = LazySrcLoc::unneeded());

    InstRef block(std::span<const InstRef> body,
                  LazySrcLoc src = LazySrcLoc::unneeded());

    InstRef loop(std::span<const InstRef> body,
                 LazySrcLoc src = LazySrcLoc::unneeded());

    InstRef condbr(InstRef cond, InstRef then_block, InstRef else_block,
                   LazySrcLoc src = LazySrcLoc::unneeded());

    InstRef ret(InstRef value, LazySrcLoc src = LazySrcLoc::unneeded());

private:
    CIR& cir_;
};

} // namespace cora::cir

#endif // CORA_CIR_BUILDER_H
