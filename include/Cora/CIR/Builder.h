/**
 * @file Builder.h
 * @brief Provides a thin emission facade over `CIR` for literals,
 *        operations, functions, control flow, and aggregate projections.
 *
 * `Builder` does not own storage and does not perform type checking; every
 * method appends to the referenced `CIR` and returns a stable `InstRef`.
 */
#ifndef CORA_CIR_BUILDER_H
#define CORA_CIR_BUILDER_H

#include <Cora/CIR/CIR.h>

#include <span>
#include <string_view>

namespace cora::cir
{

    /**
     * @brief One name/type pair used when emitting a struct type.
     */
    struct StructFieldDef
    {
        std::string_view name; ///< Field spelling borrowed from the caller.
        std::string_view type; ///< Field type spelling borrowed from the caller.
    };

    /**
     * @brief Appends CIR instructions to an existing container.
     *
     * The builder stores only a reference to the destination `CIR`; the CIR
     * must outlive the builder. All methods are non-const because they append
     * instructions or payloads. The builder is not thread-safe.
     */
    class Builder
    {
    public:
        /**
         * @brief Creates a builder bound to `cir`.
         *
         * @param[in,out] cir Destination representation; must outlive the
         *        builder.
         */
        explicit Builder(CIR &cir) : cir_(cir) {}

        // ---- literals ------------------------------------------------------------
        /**
         * @brief Emits an integer literal.
         *
         * @param[in] value Literal bit pattern.
         * @param[in] src Optional lazy source location.
         * @return Reference to the emitted instruction.
         */
        InstRef int_lit(int64_t value, LazySrcLoc src = LazySrcLoc::unneeded());
        /**
         * @brief Emits a floating-point literal.
         *
         * @param[in] value Literal value.
         * @param[in] src Optional lazy source location.
         * @return Reference to the emitted instruction.
         */
        InstRef float_lit(double value, LazySrcLoc src = LazySrcLoc::unneeded());
        /**
         * @brief Emits an interned string literal.
         *
         * @param[in] s String to intern and store.
         * @param[in] src Optional lazy source location.
         * @return Reference to the emitted instruction.
         */
        InstRef string_lit(std::string_view s, LazySrcLoc src = LazySrcLoc::unneeded());
        /**
         * @brief Emits a boolean literal.
         *
         * @param[in] value Boolean value.
         * @param[in] src Optional lazy source location.
         * @return Reference to the emitted instruction.
         */
        InstRef bool_lit(bool value, LazySrcLoc src = LazySrcLoc::unneeded());
        /**
         * @brief Emits a character literal.
         *
         * @param[in] value Unicode scalar value.
         * @param[in] src Optional lazy source location.
         * @return Reference to the emitted instruction.
         */
        InstRef char_lit(uint32_t value, LazySrcLoc src = LazySrcLoc::unneeded());
        /**
         * @brief Emits a null literal.
         *
         * @param[in] src Optional lazy source location.
         * @return Reference to the emitted instruction.
         */
        InstRef null_lit(LazySrcLoc src = LazySrcLoc::unneeded());

        // ---- operations ----------------------------------------------------------
        /**
         * @brief Emits a binary operation with two operand references.
         *
         * @param[in] op Binary opcode.
         * @param[in] lhs Left operand.
         * @param[in] rhs Right operand.
         * @param[in] src Optional lazy source location.
         * @return Reference to the emitted instruction.
         */
        InstRef bin_op(Inst::Tag op, InstRef lhs, InstRef rhs,
                       LazySrcLoc src = LazySrcLoc::unneeded());
        /**
         * @brief Emits a unary operation.
         *
         * @param[in] op Unary opcode.
         * @param[in] value Operand reference.
         * @param[in] src Optional lazy source location.
         * @return Reference to the emitted instruction.
         */
        InstRef unary_op(Inst::Tag op, InstRef value,
                         LazySrcLoc src = LazySrcLoc::unneeded());
        /**
         * @brief Emits an unresolved symbol name.
         *
         * @param[in] name Symbol spelling.
         * @param[in] src Optional lazy source location.
         * @return Reference to the emitted instruction.
         */
        InstRef symbol(std::string_view name,
                       LazySrcLoc src = LazySrcLoc::unneeded());
        /**
         * @brief Emits a resolved symbol reference with a canonical ID.
         *
         * @param[in] name Symbol spelling retained for diagnostics.
         * @param[in] symbol_id Canonical intern-pool symbol identifier.
         * @param[in] src Optional lazy source location.
         * @return Reference to the emitted instruction.
         */
        InstRef symbol_ref(std::string_view name, uint32_t symbol_id,
                           LazySrcLoc src = LazySrcLoc::unneeded());
        /**
         * @brief Emits a function parameter binding.
         *
         * @param[in] name Parameter spelling.
         * @param[in] type Source type spelling.
         * @param[in] src Optional lazy source location.
         * @return Reference to the emitted instruction.
         */
        InstRef param(std::string_view name, std::string_view type,
                      LazySrcLoc src = LazySrcLoc::unneeded());
        /**
         * @brief Emits a stack slot binding.
         *
         * @param[in] name Local spelling.
         * @param[in] type Source type spelling.
         * @param[in] src Optional lazy source location.
         * @return Reference to the emitted instruction.
         */
        InstRef alloca_slot(std::string_view name, std::string_view type,
                            LazySrcLoc src = LazySrcLoc::unneeded());
        /**
         * @brief Emits a store into a place.
         *
         * @param[in] place Destination place.
         * @param[in] value Value to store.
         * @param[in] src Optional lazy source location.
         * @return Reference to the emitted instruction.
         */
        InstRef store(InstRef place, InstRef value,
                      LazySrcLoc src = LazySrcLoc::unneeded());
        /**
         * @brief Emits a load from a place.
         *
         * @param[in] place Source place.
         * @param[in] src Optional lazy source location.
         * @return Reference to the emitted instruction.
         */
        InstRef load(InstRef place, LazySrcLoc src = LazySrcLoc::unneeded());
        /**
         * @brief Emits a function definition.
         *
         * @param[in] name Function spelling.
         * @param[in] return_type Source return-type spelling.
         * @param[in] params Parameter instructions.
         * @param[in] body Function body block.
         * @param[in] src Optional lazy source location.
         * @return Reference to the emitted instruction.
         */
        InstRef function(std::string_view name, std::string_view return_type,
                         std::span<const InstRef> params, InstRef body,
                         LazySrcLoc src = LazySrcLoc::unneeded());

        /**
         * @brief Emits a call instruction.
         *
         * @param[in] callee Function value.
         * @param[in] args Argument values.
         * @param[in] src Optional lazy source location.
         * @return Reference to the emitted instruction.
         */
        InstRef call(InstRef callee, std::span<const InstRef> args,
                     LazySrcLoc src = LazySrcLoc::unneeded());

        /**
         * @brief Emits an ordered block.
         *
         * @param[in] body Instructions contained in the block.
         * @param[in] src Optional lazy source location.
         * @return Reference to the emitted block.
         */
        InstRef block(std::span<const InstRef> body,
                      LazySrcLoc src = LazySrcLoc::unneeded());

        /**
         * @brief Emits a loop block.
         *
         * @param[in] body Instructions contained in the loop.
         * @param[in] src Optional lazy source location.
         * @return Reference to the emitted loop.
         */
        InstRef loop(std::span<const InstRef> body,
                     LazySrcLoc src = LazySrcLoc::unneeded());

        /**
         * @brief Emits a conditional branch.
         *
         * @param[in] cond Boolean condition.
         * @param[in] then_block Block taken when true.
         * @param[in] else_block Block taken when false.
         * @param[in] src Optional lazy source location.
         * @return Reference to the emitted instruction.
         */
        InstRef condbr(InstRef cond, InstRef then_block, InstRef else_block,
                       LazySrcLoc src = LazySrcLoc::unneeded());

        /**
         * @brief Emits an unconditional branch.
         *
         * @param[in] target Destination block.
         * @param[in] src Optional lazy source location.
         * @return Reference to the emitted instruction.
         */
        InstRef br(InstRef target, LazySrcLoc src = LazySrcLoc::unneeded());

        /**
         * @brief Emits a branch placeholder whose target is patched later.
         *
         * Used to lower `break` and `continue` before the loop exit or header
         * instruction exists.
         *
         * @param[in] src Optional lazy source location.
         * @return Reference to the placeholder branch.
         */
        InstRef br_forward(LazySrcLoc src = LazySrcLoc::unneeded());

        /**
         * @brief Emits a return from the active function.
         *
         * @param[in] value Returned value, or an invalid reference for `void`.
         * @param[in] src Optional lazy source location.
         * @return Reference to the emitted instruction.
         */
        InstRef ret(InstRef value, LazySrcLoc src = LazySrcLoc::unneeded());

        // ---- aggregates / projections -------------------------------------------
        /**
         * @brief Emits an aggregate initializer.
         *
         * @param[in] elements Element values in order.
         * @param[in] src Optional lazy source location.
         * @return Reference to the emitted instruction.
         */
        InstRef aggregate_init(std::span<const InstRef> elements,
                               LazySrcLoc src = LazySrcLoc::unneeded());
        /**
         * @brief Emits a struct field projection.
         *
         * @param[in] base Base place or value.
         * @param[in] field_index Field ordinal within the struct.
         * @param[in] src Optional lazy source location.
         * @return Reference to the emitted projection.
         */
        InstRef field_access(InstRef base, uint32_t field_index,
                             LazySrcLoc src = LazySrcLoc::unneeded());
        /**
         * @brief Emits an index projection.
         *
         * @param[in] base Array/slice place or value.
         * @param[in] index Index value.
         * @param[in] src Optional lazy source location.
         * @return Reference to the emitted projection.
         */
        InstRef index(InstRef base, InstRef index,
                      LazySrcLoc src = LazySrcLoc::unneeded());
        /**
         * @brief Emits a length query for an array or slice.
         *
         * @param[in] value Array/slice value.
         * @param[in] src Optional lazy source location.
         * @return Reference to the emitted instruction.
         */
        InstRef len(InstRef value, LazySrcLoc src = LazySrcLoc::unneeded());
        /**
         * @brief Emits a value conversion.
         *
         * @param[in] value Value to convert.
         * @param[in] type_id Destination interned type.
         * @param[in] src Optional lazy source location.
         * @return Reference to the emitted instruction.
         */
        InstRef cast(InstRef value, uint32_t type_id,
                     LazySrcLoc src = LazySrcLoc::unneeded());
        /**
         * @brief Emits a struct type declaration.
         *
         * @param[in] name Struct spelling.
         * @param[in] fields Field definitions in declaration order.
         * @param[in] src Optional lazy source location.
         * @return Reference to the emitted instruction.
         */
        InstRef struct_type(std::string_view name,
                            std::span<const StructFieldDef> fields,
                            LazySrcLoc src = LazySrcLoc::unneeded());

        // ---- forward references -------------------------------------------------
        /**
         * @brief Emits an invalid placeholder instruction.
         *
         * @param[in] src Optional lazy source location.
         * @return Reference to the placeholder, to be replaced by `patch`.
         */
        InstRef placeholder(LazySrcLoc src = LazySrcLoc::unneeded());
        /**
         * @brief Replaces a previously emitted instruction.
         *
         * @param[in] ref Instruction to replace.
         * @param[in] tag New opcode.
         * @param[in] data New payload.
         * @param[in] src New lazy source location.
         * @return `ref`, for chaining.
         */
        InstRef patch(InstRef ref, Inst::Tag tag, Inst::Data data,
                      LazySrcLoc src = LazySrcLoc::unneeded());

    private:
        CIR &cir_; ///< Destination CIR; borrowed for the builder's lifetime.
    };

} // namespace cora::cir

#endif // CORA_CIR_BUILDER_H
