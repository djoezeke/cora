#ifndef CORA_AIR_CFG_H
#define CORA_AIR_CFG_H

#include <Cora/CIR/CIR.h>
#include <Cora/Lexer/Token.h>
#include <Cora/Support/SourceLocation.h>

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace cora::air
{
    constexpr std::uint32_t CfgNoValue = 0xFFFFFFFFu;
    constexpr std::uint32_t CfgNoBlock = 0xFFFFFFFFu;

    /// Flat, SSA-like CFG used by analyses and native backends.
    ///
    /// Every value-producing instruction defines a unique SSA id
    /// (`result`). Control flow is represented only by `Branch`, `CondBranch`
    /// and `Return` terminators, so a basic block is a linear instruction
    /// range that ends in exactly one of them.
    enum class CfgOp : std::uint8_t
    {
        Invalid = 0,
        Param,
        ConstInt,
        ConstFloat,
        ConstBool,
        ConstString,
        Unary,
        Binary,
        Call,
        StructInit,
        FieldAccess,
        Return,
        Branch,
        CondBranch,
        Phi,
    };

    [[nodiscard]] const char *cfgOpName(CfgOp op) noexcept;

    struct CfgInstruction
    {
        CfgOp op = CfgOp::Invalid;
        std::uint32_t result = CfgNoValue;
        cir::TIndex type = cir::TNull;

        Token::Tag token_op = Token::Tag::T_EOF;
        std::uint32_t lhs = CfgNoValue;
        std::uint32_t rhs = CfgNoValue;

        std::int64_t int_value = 0;
        double float_value = 0.0;
        bool bool_value = false;
        std::string string_value;

        std::string callee;
        std::vector<std::uint32_t> args;
        /// (value, predecessor block) pairs for phi nodes.
        std::vector<std::pair<std::uint32_t, std::uint32_t>> incoming;

        std::uint32_t target = CfgNoBlock;
        std::uint32_t true_block = CfgNoBlock;
        std::uint32_t false_block = CfgNoBlock;

        core::SourceSpan span{};
    };

    struct CfgBlock
    {
        std::uint32_t id = 0;
        std::string name;
        std::vector<std::uint32_t> instructions;
    };

    struct CfgFunction
    {
        std::string name;
        cir::BIndex body = cir::BNull;
        cir::TIndex return_type = cir::TNull;
        std::vector<cir::TIndex> param_types;
        std::vector<std::string> param_names;
        std::vector<CfgInstruction> instructions;
        std::vector<CfgBlock> blocks;
        std::uint32_t entry = 0;
        std::uint32_t next_value = 1;
    };

    struct CfgModule
    {
        std::string module_id;
        std::vector<CfgFunction> functions;
        std::vector<std::string> errors;
        bool verified = false;
    };

    [[nodiscard]] CfgModule lowerToCfg(const cir::CIR &module);
    [[nodiscard]] bool verify(const CfgModule &module,
                              std::string *error = nullptr);

} // namespace cora::air

#endif // CORA_AIR_CFG_H
