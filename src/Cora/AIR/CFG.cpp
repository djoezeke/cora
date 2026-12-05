#include <Cora/AIR/CFG.h>

#include <algorithm>
#include <cstddef>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace cora::air
{
    namespace
    {
        constexpr std::uint32_t NoValue = CfgNoValue;

        class Builder final
        {
        public:
            explicit Builder(CfgModule &module) : m_module(module) {}

            void lowerFunction(const cir::CIR &cir, const cir::Body &body)
            {
                m_cir = &cir;
                m_body = &body;

                CfgFunction function;
                function.name = body.name;
                function.body = body.index;
                function.return_type = body.return_type;
                for (const cir::Param &param : body.params)
                {
                    function.param_names.push_back(
                        std::string(cir.string(param.name)));
                    function.param_types.push_back(param.type_ref);
                }

                CfgBlock entry;
                entry.id = 0;
                entry.name = "entry";
                function.blocks.push_back(std::move(entry));
                function.entry = 0;

                const std::size_t function_index = m_module.functions.size();
                m_module.functions.push_back(std::move(function));
                m_function = &m_module.functions[function_index];

                m_locals.clear();
                m_scopes.clear();
                m_values.clear();
                m_loops.clear();
                m_current_block = m_function->entry;
                m_terminated = false;
                m_had_error = false;

                for (std::size_t index = 0;
                     index < m_function->param_names.size(); ++index)
                {
                    CfgInstruction instruction;
                    instruction.op = CfgOp::Param;
                    instruction.type =
                        index < m_function->param_types.size()
                            ? m_function->param_types[index]
                            : cir::TNull;
                    const std::uint32_t value = emitValue(instruction);
                    m_locals[m_function->param_names[index]] = value;
                }

                pushScope();
                for (const cir::IIndex root : body.roots)
                    lowerStatement(root);
                popScope();

                if (!m_terminated)
                    emitDefaultReturn();
                m_function = nullptr;
                m_cir = nullptr;
                m_body = nullptr;
            }

            [[nodiscard]] bool hadError() const noexcept { return m_had_error; }

        private:
            [[nodiscard]] std::uint32_t newValue()
            {
                return m_function->next_value++;
            }

            std::uint32_t emitValue(CfgInstruction instruction)
            {
                const std::uint32_t value = newValue();
                instruction.result = value;
                const std::uint32_t index =
                    static_cast<std::uint32_t>(m_function->instructions.size());
                m_function->instructions.push_back(std::move(instruction));
                m_function->blocks[m_current_block].instructions.push_back(index);
                return value;
            }

            void emit(CfgInstruction instruction)
            {
                const std::uint32_t index =
                    static_cast<std::uint32_t>(m_function->instructions.size());
                m_function->instructions.push_back(std::move(instruction));
                m_function->blocks[m_current_block].instructions.push_back(index);
            }

            [[nodiscard]] std::uint32_t newBlock(std::string name)
            {
                CfgBlock block;
                block.id = static_cast<std::uint32_t>(m_function->blocks.size());
                block.name = std::move(name);
                m_function->blocks.push_back(std::move(block));
                return m_function->blocks.back().id;
            }

            void startBlock(std::uint32_t block)
            {
                m_current_block = block;
                m_terminated = false;
            }

            void emitBranch(std::uint32_t target)
            {
                CfgInstruction instruction;
                instruction.op = CfgOp::Branch;
                instruction.target = target;
                emit(std::move(instruction));
                m_terminated = true;
            }

            void emitCondBranch(std::uint32_t condition, std::uint32_t when_true,
                                std::uint32_t when_false)
            {
                CfgInstruction instruction;
                instruction.op = CfgOp::CondBranch;
                instruction.lhs = condition;
                instruction.true_block = when_true;
                instruction.false_block = when_false;
                emit(std::move(instruction));
                m_terminated = true;
            }

            void emitDefaultReturn()
            {
                CfgInstruction instruction;
                instruction.op = CfgOp::Return;
                if (m_function->return_type != cir::TNull)
                {
                    CfgInstruction zero;
                    zero.op = CfgOp::ConstInt;
                    zero.type = m_function->return_type;
                    instruction.lhs = emitValue(std::move(zero));
                }
                emit(std::move(instruction));
                m_terminated = true;
            }

            void pushScope() { m_scopes.emplace_back(); }
            void popScope()
            {
                if (!m_scopes.empty())
                    m_scopes.pop_back();
            }
            void declareLocal(const std::string &name, std::uint32_t value)
            {
                if (!m_scopes.empty())
                    m_scopes.back()[name] = value;
            }
            [[nodiscard]] std::uint32_t lookupLocal(
                const std::string &name) const
            {
                if (name.empty())
                    return NoValue;
                for (auto scope = m_scopes.rbegin(); scope != m_scopes.rend();
                     ++scope)
                {
                    const auto found = scope->find(name);
                    if (found != scope->end())
                        return found->second;
                }
                const auto found = m_locals.find(name);
                return found == m_locals.end() ? NoValue : found->second;
            }

            [[nodiscard]] cir::Inst cirInstruction(cir::IIndex index) const
            {
                if (m_body == nullptr || index >= m_body->insts.size())
                    return {};
                return m_body->insts[index];
            }

            void error(const std::string &message)
            {
                m_had_error = true;
                m_module.errors.push_back(message);
            }

            [[nodiscard]] std::uint32_t lowerConstant(std::int64_t value,
                                                      cir::TIndex type)
            {
                CfgInstruction instruction;
                instruction.op = CfgOp::ConstInt;
                instruction.type = type;
                instruction.int_value = value;
                return emitValue(std::move(instruction));
            }

            [[nodiscard]] std::uint32_t lowerExpression(cir::IIndex index)
            {
                if (index == cir::INull)
                    return lowerConstant(0, cir::TNull);

                const auto cached = m_values.find(index);
                if (cached != m_values.end())
                    return cached->second;

                const cir::Inst value = cirInstruction(index);
                std::uint32_t result = NoValue;
                switch (value.tag)
                {
                case cir::Tag::IntLit:
                case cir::Tag::CharLit:
                {
                    CfgInstruction instruction;
                    instruction.op = CfgOp::ConstInt;
                    instruction.type = value.type_ref;
                    instruction.int_value = value.int_value;
                    result = emitValue(std::move(instruction));
                    break;
                }
                case cir::Tag::FloatLit:
                {
                    CfgInstruction instruction;
                    instruction.op = CfgOp::ConstFloat;
                    instruction.type = value.type_ref;
                    instruction.float_value = value.float_value;
                    result = emitValue(std::move(instruction));
                    break;
                }
                case cir::Tag::BoolLit:
                {
                    CfgInstruction instruction;
                    instruction.op = CfgOp::ConstBool;
                    instruction.type = value.type_ref;
                    instruction.bool_value = value.bool_value;
                    result = emitValue(std::move(instruction));
                    break;
                }
                case cir::Tag::StringLit:
                {
                    CfgInstruction instruction;
                    instruction.op = CfgOp::ConstString;
                    instruction.type = value.type_ref;
                    instruction.string_value =
                        std::string(m_cir->string(value.name));
                    result = emitValue(std::move(instruction));
                    break;
                }
                case cir::Tag::NullLit:
                    result = lowerConstant(0, value.type_ref);
                    break;
                case cir::Tag::Identifier:
                {
                    const std::string name(m_cir->string(value.name));
                    result = lookupLocal(name);
                    if (result == NoValue)
                    {
                        error("unresolved value '" + name + "'");
                        result = lowerConstant(0, value.type_ref);
                    }
                    break;
                }
                case cir::Tag::Paren:
                case cir::Tag::ExprStmt:
                    result = lowerExpression(value.a);
                    break;
                case cir::Tag::Unary:
                {
                    CfgInstruction instruction;
                    instruction.op = CfgOp::Unary;
                    instruction.type = value.type_ref;
                    instruction.token_op = value.op;
                    instruction.lhs = lowerExpression(value.a);
                    result = emitValue(std::move(instruction));
                    break;
                }
                case cir::Tag::Binary:
                {
                    CfgInstruction instruction;
                    instruction.op = CfgOp::Binary;
                    instruction.type = value.type_ref;
                    instruction.token_op = value.op;
                    instruction.lhs = lowerExpression(value.a);
                    instruction.rhs = lowerExpression(value.b);
                    result = emitValue(std::move(instruction));
                    break;
                }
                case cir::Tag::Assign:
                {
                    const cir::Inst target = cirInstruction(value.a);
                    if (target.tag == cir::Tag::Identifier)
                    {
                        const std::string name(m_cir->string(target.name));
                        const std::uint32_t assigned =
                            lowerExpression(value.b);
                        if (lookupLocal(name) != NoValue)
                        {
                            for (auto scope = m_scopes.rbegin();
                                 scope != m_scopes.rend(); ++scope)
                            {
                                const auto found = scope->find(name);
                                if (found != scope->end())
                                {
                                    found->second = assigned;
                                    break;
                                }
                            }
                        }
                        else
                        {
                            m_locals[name] = assigned;
                        }
                        result = assigned;
                    }
                    else
                    {
                        CfgInstruction instruction;
                        instruction.op = CfgOp::Binary;
                        instruction.type = value.type_ref;
                        instruction.token_op = value.op;
                        instruction.lhs = lowerExpression(value.a);
                        instruction.rhs = lowerExpression(value.b);
                        result = emitValue(std::move(instruction));
                    }
                    break;
                }
                case cir::Tag::Call:
                {
                    const cir::Inst callee = cirInstruction(value.a);
                    CfgInstruction instruction;
                    instruction.op = CfgOp::Call;
                    instruction.type = value.type_ref;
                    if (callee.tag == cir::Tag::Identifier)
                        instruction.callee =
                            std::string(m_cir->string(callee.name));
                    const cir::ListView args =
                        m_cir->extraList(*m_body, value.extra,
                                         value.extra_count);
                    for (const std::uint32_t argument : args)
                        instruction.args.push_back(lowerExpression(argument));
                    result = emitValue(std::move(instruction));
                    break;
                }
                case cir::Tag::StructInit:
                {
                    if (value.type_ref == cir::TNull ||
                        value.type_ref >= m_cir->types.size() ||
                        m_cir->types[value.type_ref].kind !=
                            cir::TypeRefKind::Named)
                    {
                        error("struct initializer has no named type");
                        result = lowerConstant(0, value.type_ref);
                        break;
                    }
                    const std::string type_name(
                        m_cir->string(m_cir->types[value.type_ref].name));
                    const cir::Body *struct_body = nullptr;
                    for (const cir::Body &candidate : m_cir->bodies)
                    {
                        if (!candidate.is_function &&
                            candidate.name == type_name)
                        {
                            struct_body = &candidate;
                            break;
                        }
                    }
                    if (struct_body == nullptr)
                    {
                        error("unknown struct type '" + type_name + "'");
                        result = lowerConstant(0, value.type_ref);
                        break;
                    }

                    std::unordered_map<std::string, cir::IIndex> initializers;
                    const cir::ListView fields = m_cir->extraList(
                        *m_body, value.extra, value.extra_count);
                    for (std::size_t field = 0; field + 1 < fields.size();
                         field += 2)
                    {
                        initializers[std::string(m_cir->string(fields[field]))] =
                            fields[field + 1];
                    }

                    CfgInstruction instruction;
                    instruction.op = CfgOp::StructInit;
                    instruction.type = value.type_ref;
                    instruction.callee = type_name;
                    for (const cir::Field &field : struct_body->fields)
                    {
                        const std::string field_name(
                            m_cir->string(field.name));
                        const auto initializer = initializers.find(field_name);
                        instruction.args.push_back(
                            initializer == initializers.end()
                                ? lowerConstant(0, field.type_ref)
                                : lowerExpression(initializer->second));
                    }
                    result = emitValue(std::move(instruction));
                    break;
                }
                case cir::Tag::FieldAccess:
                {
                    CfgInstruction instruction;
                    instruction.op = CfgOp::FieldAccess;
                    instruction.type = value.type_ref;
                    instruction.callee =
                        std::string(m_cir->string(value.name));
                    instruction.lhs = lowerExpression(value.a);
                    result = emitValue(std::move(instruction));
                    break;
                }
                default:
                    error("CFG lowering does not support this expression");
                    result = lowerConstant(0, value.type_ref);
                    break;
                }

                m_values.emplace(index, result);
                return result;
            }

            void lowerStatement(cir::IIndex index)
            {
                if (index == cir::INull || m_terminated)
                    return;
                const cir::Inst value = cirInstruction(index);
                switch (value.tag)
                {
                case cir::Tag::Block:
                {
                    pushScope();
                    const cir::ListView children =
                        m_cir->extraList(*m_body, value.extra,
                                         value.extra_count);
                    for (const std::uint32_t child : children)
                    {
                        if (m_terminated)
                            break;
                        lowerStatement(child);
                    }
                    popScope();
                    break;
                }
                case cir::Tag::LetDecl:
                {
                    const std::string name(m_cir->string(value.name));
                    const cir::IIndex initializer =
                        value.b != cir::INull ? value.b : value.a;
                    const std::uint32_t initial =
                        initializer == cir::INull
                            ? lowerConstant(0, value.type_ref)
                            : lowerExpression(initializer);
                    declareLocal(name, initial);
                    break;
                }
                case cir::Tag::ExprStmt:
                    (void)lowerExpression(value.a);
                    break;
                case cir::Tag::Return:
                {
                    CfgInstruction instruction;
                    instruction.op = CfgOp::Return;
                    if (value.a != cir::INull)
                    {
                        instruction.lhs = lowerExpression(value.a);
                        const cir::Inst returned = cirInstruction(value.a);
                        instruction.type = returned.type_ref;
                    }
                    emit(std::move(instruction));
                    m_terminated = true;
                    break;
                }
                case cir::Tag::If:
                {
                    const std::uint32_t condition = lowerExpression(value.a);
                    const std::uint32_t then_block = newBlock("if.then");
                    const std::uint32_t else_block = newBlock("if.else");
                    const std::uint32_t merge_block = newBlock("if.end");
                    emitCondBranch(condition, then_block, else_block);

                    startBlock(then_block);
                    lowerStatement(value.b);
                    if (!m_terminated)
                        emitBranch(merge_block);

                    startBlock(else_block);
                    if (value.c != cir::INull)
                        lowerStatement(value.c);
                    if (!m_terminated)
                        emitBranch(merge_block);

                    startBlock(merge_block);
                    break;
                }
                case cir::Tag::While:
                {
                    const std::uint32_t condition_block = newBlock("while.cond");
                    const std::uint32_t body_block = newBlock("while.body");
                    const std::uint32_t end_block = newBlock("while.end");
                    emitBranch(condition_block);

                    startBlock(condition_block);
                    const std::uint32_t condition = lowerExpression(value.a);
                    emitCondBranch(condition, body_block, end_block);

                    startBlock(body_block);
                    m_loops.push_back({end_block, condition_block});
                    lowerStatement(value.b);
                    m_loops.pop_back();
                    if (!m_terminated)
                        emitBranch(condition_block);

                    startBlock(end_block);
                    break;
                }
                case cir::Tag::Break:
                case cir::Tag::Continue:
                {
                    if (m_loops.empty())
                    {
                        error("break/continue outside a loop");
                        break;
                    }
                    emitBranch(value.tag == cir::Tag::Break
                                   ? m_loops.back().first
                                   : m_loops.back().second);
                    break;
                }
                case cir::Tag::Defer:
                    // Deferred statements are still emitted in source order
                    // until scope-exit scheduling is implemented.
                    lowerStatement(value.a);
                    break;
                default:
                    (void)lowerExpression(index);
                    break;
                }
            }

            CfgModule &m_module;
            const cir::CIR *m_cir = nullptr;
            const cir::Body *m_body = nullptr;
            CfgFunction *m_function = nullptr;

            std::unordered_map<std::string, std::uint32_t> m_locals;
            std::vector<std::unordered_map<std::string, std::uint32_t>> m_scopes;
            std::unordered_map<cir::IIndex, std::uint32_t> m_values;
            std::vector<std::pair<std::uint32_t, std::uint32_t>> m_loops;

            std::uint32_t m_current_block = 0;
            bool m_terminated = false;
            bool m_had_error = false;
        };

        [[nodiscard]] bool isTerminator(CfgOp op) noexcept
        {
            return op == CfgOp::Return || op == CfgOp::Branch ||
                   op == CfgOp::CondBranch;
        }
    } // namespace

    const char *cfgOpName(CfgOp op) noexcept
    {
        switch (op)
        {
        case CfgOp::Invalid:
            return "invalid";
        case CfgOp::Param:
            return "param";
        case CfgOp::ConstInt:
            return "const.int";
        case CfgOp::ConstFloat:
            return "const.float";
        case CfgOp::ConstBool:
            return "const.bool";
        case CfgOp::ConstString:
            return "const.string";
        case CfgOp::Unary:
            return "unary";
        case CfgOp::Binary:
            return "binary";
        case CfgOp::Call:
            return "call";
        case CfgOp::StructInit:
            return "struct.init";
        case CfgOp::FieldAccess:
            return "field.access";
        case CfgOp::Return:
            return "return";
        case CfgOp::Branch:
            return "branch";
        case CfgOp::CondBranch:
            return "condbranch";
        case CfgOp::Phi:
            return "phi";
        }
        return "?";
    }

    CfgModule lowerToCfg(const cir::CIR &module)
    {
        CfgModule result;
        Builder builder(result);
        for (const cir::Body &body : module.bodies)
        {
            if (!body.is_function)
                continue;
            builder.lowerFunction(module, body);
        }
        std::string error;
        result.verified = verify(result, &error);
        if (!result.verified && !error.empty())
            result.errors.push_back(error);
        return result;
    }

    bool verify(const CfgModule &module, std::string *error)
    {
        auto fail = [error](const std::string &message)
        {
            if (error != nullptr)
                *error = message;
            return false;
        };

        for (const CfgFunction &function : module.functions)
        {
            if (function.blocks.empty())
                return fail("function '" + function.name +
                            "' has no basic blocks");
            if (function.entry >= function.blocks.size())
                return fail("function '" + function.name +
                            "' has an invalid entry block");

            std::unordered_set<std::uint32_t> defined;
            for (const CfgBlock &block : function.blocks)
            {
                if (block.instructions.empty())
                    return fail("block '" + block.name + "' is empty");

                for (const std::uint32_t index : block.instructions)
                {
                    if (index >= function.instructions.size())
                        return fail("block '" + block.name +
                                    "' references an invalid instruction");
                    const CfgInstruction &instruction =
                        function.instructions[index];
                    if (instruction.op == CfgOp::Invalid)
                        return fail("invalid instruction in block '" +
                                    block.name + "'");

                    const auto check_value =
                        [&](std::uint32_t value) -> bool
                    {
                        return value == CfgNoValue ||
                               defined.find(value) != defined.end();
                    };
                    if (instruction.op != CfgOp::Phi)
                    {
                        if (!check_value(instruction.lhs) ||
                            !check_value(instruction.rhs))
                            return fail("use before definition in block '" +
                                        block.name + "'");
                        for (const std::uint32_t argument : instruction.args)
                            if (!check_value(argument))
                                return fail(
                                    "call argument use before definition in "
                                    "block '" +
                                    block.name + "'");
                    }
                    else
                    {
                        for (const auto &incoming : instruction.incoming)
                        {
                            if (!check_value(incoming.first))
                                return fail(
                                    "phi value use before definition in block '" +
                                    block.name + "'");
                            if (incoming.second >= function.blocks.size())
                                return fail(
                                    "phi predecessor is invalid in block '" +
                                    block.name + "'");
                        }
                    }

                    if (instruction.op == CfgOp::Branch &&
                        instruction.target >= function.blocks.size())
                        return fail("branch target is invalid in block '" +
                                    block.name + "'");
                    if (instruction.op == CfgOp::CondBranch &&
                        (instruction.true_block >= function.blocks.size() ||
                         instruction.false_block >= function.blocks.size()))
                        return fail("conditional branch target is invalid in "
                                    "block '" +
                                    block.name + "'");

                    if (instruction.result != CfgNoValue)
                        defined.insert(instruction.result);
                }

                const CfgInstruction &terminator =
                    function.instructions[block.instructions.back()];
                if (!isTerminator(terminator.op))
                    return fail("block '" + block.name +
                                "' does not end in a terminator");
            }
        }
        return true;
    }

} // namespace cora::air
