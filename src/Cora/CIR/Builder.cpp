#include <Cora/CIR/Builder.h>

namespace cora::cir {

InstRef Builder::int_lit(int64_t value, LazySrcLoc src) {
    InstRef ref = cir_.push(Inst::Tag::int_literal, static_cast<uint64_t>(value));
    cir_.set_src(ref.index, src);
    return ref;
}

InstRef Builder::float_lit(double value, LazySrcLoc src) {
    uint64_t bits;
    static_assert(sizeof(bits) == sizeof(value));
    std::memcpy(&bits, &value, sizeof(bits));
    InstRef ref = cir_.push(Inst::Tag::float_literal, bits);
    cir_.set_src(ref.index, src);
    return ref;
}

InstRef Builder::string_lit(std::string_view s, LazySrcLoc src) {
    uint32_t offset = cir_.intern_string(s);
    // Store the 32‑bit offset in the low 32 bits of `data`.
    InstRef ref = cir_.push(Inst::Tag::string_literal, offset);
    cir_.set_src(ref.index, src);
    return ref;
}

InstRef Builder::bin_op(Inst::Tag op, InstRef lhs, InstRef rhs, LazySrcLoc src) {
    // Pack two 32‑bit refs into the 64‑bit data field.
    uint64_t packed = (static_cast<uint64_t>(rhs.index) << 32) | lhs.index;
    InstRef ref = cir_.push(op, packed);
    cir_.set_src(ref.index, src);
    return ref;
}

InstRef Builder::call(InstRef callee, std::span<const InstRef> args,
                      LazySrcLoc src) {
    uint32_t extra_idx = cir_.extra_append(callee.index);
    for (InstRef arg : args) {
        cir_.extra_append(arg.index);
    }
    // `data` holds the index into `extra` plus the argument count in the high 32 bits.
    uint64_t data = (static_cast<uint64_t>(args.size()) << 32) | extra_idx;
    InstRef ref = cir_.push(Inst::Tag::call, data);
    cir_.set_src(ref.index, src);
    return ref;
}

InstRef Builder::block(std::span<const InstRef> body, LazySrcLoc src) {
    uint32_t extra_idx = static_cast<uint32_t>(cir_.extra.size());
    for (InstRef inst : body) {
        cir_.extra_append(inst.index);
    }
    InstRef ref = cir_.push(Inst::Tag::block, extra_idx);
    cir_.set_src(ref.index, src);
    return ref;
}

InstRef Builder::loop(std::span<const InstRef> body, LazySrcLoc src) {
    uint32_t extra_idx = static_cast<uint32_t>(cir_.extra.size());
    for (InstRef inst : body) {
        cir_.extra_append(inst.index);
    }
    InstRef ref = cir_.push(Inst::Tag::loop, extra_idx);
    cir_.set_src(ref.index, src);
    return ref;
}

InstRef Builder::condbr(InstRef cond, InstRef then_block, InstRef else_block,
                        LazySrcLoc src) {
    // Append the three instruction references to the extra array.
    uint32_t extra_idx = cir_.extra_append({cond.index, then_block.index, else_block.index});
    InstRef ref = cir_.push(Inst::Tag::condbr, extra_idx);
    cir_.set_src(ref.index, src);
    return ref;
}

InstRef Builder::ret(InstRef value, LazySrcLoc src) {
    InstRef ref = cir_.push(Inst::Tag::ret, value.index);
    cir_.set_src(ref.index, src);
    return ref;
}

} // namespace cora::cir