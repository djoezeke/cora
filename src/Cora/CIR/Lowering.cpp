#include <Cora/CIR/Lowering.h>

#include <charconv>
#include <cstdint>
#include <string>
#include <string_view>
#include <system_error>

namespace cora::cir
{
    namespace
    {
        using AstNode = ast::Node;
        using TokenTag = cora::Token::Tag;

        [[nodiscard]] std::string decode_quoted(std::string_view text,
                                                char quote)
        {
            if (text.size() < 2 || text.front() != quote ||
                text.back() != quote)
            {
                throw LoweringError("malformed quoted literal in AST");
            }

            std::string value;
            value.reserve(text.size() - 2);
            for (std::size_t index = 1; index + 1 < text.size(); ++index)
            {
                char ch = text[index];
                if (ch != '\\')
                {
                    value.push_back(ch);
                    continue;
                }
                if (++index + 1 >= text.size())
                {
                    throw LoweringError("incomplete escape in quoted literal");
                }
                switch (text[index])
                {
                case '0':
                    value.push_back('\0');
                    break;
                case 'n':
                    value.push_back('\n');
                    break;
                case 'r':
                    value.push_back('\r');
                    break;
                case 't':
                    value.push_back('\t');
                    break;
                case '\\':
                case '\'':
                case '"':
                    value.push_back(text[index]);
                    break;
                default:
                    throw LoweringError("unsupported escape in quoted literal");
                }
            }
            return value;
        }

        [[nodiscard]] Inst::Tag binary_tag(TokenTag tag)
        {
            switch (tag)
            {
            case TokenTag::T_PLUS:
                return Inst::Tag::add;
            case TokenTag::T_MINUS:
                return Inst::Tag::sub;
            case TokenTag::T_MUL:
                return Inst::Tag::mul;
            case TokenTag::T_DIV:
                return Inst::Tag::div;
            case TokenTag::T_MOD:
                return Inst::Tag::mod;
            case TokenTag::T_BITAND:
                return Inst::Tag::bit_and;
            case TokenTag::T_BITOR:
                return Inst::Tag::bit_or;
            case TokenTag::T_XOR:
                return Inst::Tag::bit_xor;
            case TokenTag::T_SHL:
                return Inst::Tag::shl;
            case TokenTag::T_SHR:
                return Inst::Tag::shr;
            case TokenTag::T_EQ:
                return Inst::Tag::eq;
            case TokenTag::T_NEQ:
                return Inst::Tag::neq;
            case TokenTag::T_LT:
                return Inst::Tag::lt;
            case TokenTag::T_LTEQ:
                return Inst::Tag::lte;
            case TokenTag::T_GT:
                return Inst::Tag::gt;
            case TokenTag::T_GTEQ:
                return Inst::Tag::gte;
            case TokenTag::T_ANDAND:
                return Inst::Tag::and_;
            case TokenTag::T_OROR:
                return Inst::Tag::or_;
            default:
                throw LoweringError("unsupported binary operator in AST");
            }
        }

        [[nodiscard]] int64_t parse_integer(std::string_view text)
        {
            std::string digits;
            digits.reserve(text.size());
            for (char ch : text)
            {
                if (ch != '_')
                {
                    digits.push_back(ch);
                }
            }
            int base = 10;
            std::string_view value = digits;
            if (value.size() > 2 && value[0] == '0' &&
                (value[1] == 'x' || value[1] == 'X'))
            {
                base = 16;
                value.remove_prefix(2);
            }
            else if (value.size() > 2 && value[0] == '0' &&
                     (value[1] == 'b' || value[1] == 'B'))
            {
                base = 2;
                value.remove_prefix(2);
            }
            int64_t result = 0;
            const auto parsed =
                std::from_chars(value.data(), value.data() + value.size(),
                                result, base);
            if (parsed.ec != std::errc{} ||
                parsed.ptr != value.data() + value.size())
            {
                throw LoweringError("invalid integer literal during CIR lowering");
            }
            return result;
        }
    } // namespace

    Lowerer::Lowerer(const ast::AST &ast, CIR &cir)
        : ast_(ast), cir_(cir), builder_(cir_)
    {
    }

    void Lowerer::lower()
    {
        if (ast_.root == AstNode::NNull ||
            ast_.tag(ast_.root) != AstNode::Tag::Root)
        {
            throw LoweringError("cannot lower an AST without a root node");
        }

        cir_.clear();
        scopes_.clear();
        const auto &root = ast_.data(ast_.root);
        const ast::IndexList declarations =
            ast_.extra(root.extra_data.at, root.extra_data.count);
        for (AstNode::NIndex declaration : declarations)
        {
            if (ast_.tag(declaration) != AstNode::Tag::FnDecl)
            {
                throw LoweringError("CIR lowering currently supports function declarations only");
            }
            lower_fn_decl(declaration);
        }
    }

    void Lowerer::lower_fn_decl(AstNode::NIndex fn_node)
    {
        const AstNode &fn = ast_.node(fn_node);
        const std::string_view name = ast_.tokenText(fn.main_token);
        if (name.empty() || fn.data.fn_decl.body == AstNode::NNull)
        {
            throw LoweringError("CIR lowering requires a named function with a body");
        }

        scopes_.clear();
        scopes_.emplace_back();
        std::vector<InstRef> params;
        const ast::IndexList ast_params = ast_.parameters(fn_node);
        params.reserve(ast_params.size());
        for (AstNode::NIndex param_node : ast_params)
        {
            const AstNode &param = ast_.node(param_node);
            const std::string_view param_name =
                ast_.tokenText(param.main_token);
            if (param_name.empty())
            {
                throw LoweringError("CIR lowering requires named function parameters");
            }
            const std::string_view type =
                type_name(ast_.paramType(param_node));
            const InstRef param_ref = builder_.param(param_name, type,
                                                     src_loc(param_node));
            const InstRef slot = builder_.alloca_slot(param_name, type,
                                                      src_loc(param_node));
            (void)builder_.store(slot, param_ref, src_loc(param_node));
            scopes_.back().emplace(std::string(param_name), slot);
            params.push_back(param_ref);
        }

        const InstRef body = lower_block(fn.data.fn_decl.body);
        const std::string_view return_type_name =
            type_name(ast_.returnType(fn_node));
        (void)builder_.function(name, return_type_name, params, body,
                                src_loc(fn_node));
        scopes_.clear();
    }

    InstRef Lowerer::lower_stmt(AstNode::NIndex node)
    {
        switch (ast_.tag(node))
        {
        case AstNode::Tag::Block:
            return lower_block(node);
        case AstNode::Tag::LetDecl:
        case AstNode::Tag::ConstDecl:
            return lower_let(node);
        case AstNode::Tag::ExprStmt:
            return lower_expr(ast_.data(node).lhs);
        case AstNode::Tag::Return:
            return lower_return(node);
        case AstNode::Tag::IfSimple:
        case AstNode::Tag::IfFull:
            return lower_if(node);
        default:
            throw LoweringError(std::string("unsupported statement in CIR lowering: ") +
                                ast::tagName(ast_.tag(node)));
        }
    }

    InstRef Lowerer::lower_block(AstNode::NIndex node)
    {
        if (ast_.tag(node) != AstNode::Tag::Block)
        {
            return lower_body(node);
        }
        scopes_.emplace_back();
        const auto &data = ast_.data(node).extra_data;
        std::vector<InstRef> body;
        body.reserve(data.count);
        for (uint32_t index = 0; index < data.count; ++index)
        {
            body.push_back(lower_stmt(ast_.extra_data[data.at + index]));
        }
        scopes_.pop_back();
        return builder_.block(body, src_loc(node));
    }

    InstRef Lowerer::lower_body(AstNode::NIndex node)
    {
        if (node == AstNode::NNull)
        {
            return builder_.block({}, LazySrcLoc::unneeded());
        }
        if (ast_.tag(node) == AstNode::Tag::Block)
        {
            return lower_block(node);
        }
        const InstRef statement = lower_stmt(node);
        return builder_.block(std::span<const InstRef>(&statement, 1),
                              src_loc(node));
    }

    InstRef Lowerer::lower_let(AstNode::NIndex node)
    {
        const AstNode &decl = ast_.node(node);
        const std::string_view name = ast_.tokenText(decl.main_token);
        if (name.empty())
        {
            throw LoweringError("local declaration has no name");
        }
        const std::string_view type = type_name(decl.data.let_decl.type);
        const InstRef slot = builder_.alloca_slot(name, type, src_loc(node));
        if (decl.data.let_decl.init != AstNode::NNull)
        {
            const InstRef init = lower_expr(decl.data.let_decl.init);
            (void)builder_.store(slot, init, src_loc(node));
        }
        if (scopes_.empty())
        {
            scopes_.emplace_back();
        }
        scopes_.back().insert_or_assign(std::string(name), slot);
        return slot;
    }

    InstRef Lowerer::lower_assign(AstNode::NIndex node)
    {
        const AstNode &assignment = ast_.node(node);
        const AstNode::NIndex lhs = assignment.data.node_and_node.lhs;
        if (ast_.tag(lhs) != AstNode::Tag::Identifier)
        {
            throw LoweringError("CIR assignment currently requires a local variable");
        }

        const InstRef place = get_var(lhs);
        InstRef value = lower_expr(assignment.data.node_and_node.rhs);
        const TokenTag op = ast_.token(assignment.main_token).tag;
        if (op != TokenTag::T_ASSIGN)
        {
            Inst::Tag binary;
            switch (op)
            {
            case TokenTag::T_PLUSEQ:
                binary = Inst::Tag::add;
                break;
            case TokenTag::T_MINUSEQ:
                binary = Inst::Tag::sub;
                break;
            case TokenTag::T_MULEQ:
                binary = Inst::Tag::mul;
                break;
            case TokenTag::T_DIVEQ:
                binary = Inst::Tag::div;
                break;
            case TokenTag::T_MODEQ:
                binary = Inst::Tag::mod;
                break;
            default:
                throw LoweringError("unsupported compound assignment in CIR lowering");
            }
            value = builder_.bin_op(binary, builder_.load(place, src_loc(lhs)),
                                    value, src_loc(node));
        }
        return builder_.store(place, value, src_loc(node));
    }

    InstRef Lowerer::lower_if(AstNode::NIndex node)
    {
        const AstNode &conditional = ast_.node(node);
        const bool has_else = ast_.tag(node) == AstNode::Tag::IfFull;
        const AstNode::NIndex condition_node =
            has_else ? conditional.data.cond_then_else.cond
                     : conditional.data.cond_then.cond;
        const AstNode::NIndex then_node =
            has_else ? conditional.data.cond_then_else.then_body
                     : conditional.data.cond_then.then_body;
        const AstNode::NIndex else_node =
            has_else ? conditional.data.cond_then_else.else_body
                     : AstNode::NNull;
        const InstRef condition = lower_expr(condition_node);
        const InstRef then_block = lower_body(then_node);
        const InstRef else_block = lower_body(else_node);
        return builder_.condbr(condition, then_block, else_block, src_loc(node));
    }

    InstRef Lowerer::lower_return(AstNode::NIndex node)
    {
        const AstNode::NIndex value = ast_.data(node).lhs;
        return builder_.ret(value == AstNode::NNull
                                ? InstRef::invalid()
                                : lower_expr(value),
                            src_loc(node));
    }

    InstRef Lowerer::lower_expr(AstNode::NIndex node)
    {
        if (node == AstNode::NNull)
        {
            throw LoweringError("missing expression in AST");
        }
        switch (ast_.tag(node))
        {
        case AstNode::Tag::IntLit:
        case AstNode::Tag::FloatLit:
        case AstNode::Tag::StringLit:
        case AstNode::Tag::CharLit:
        case AstNode::Tag::BoolLit:
        case AstNode::Tag::NullLit:
            return lower_literal(node);
        case AstNode::Tag::Identifier:
            return lower_identifier(node);
        case AstNode::Tag::Binary:
            return lower_binary(node);
        case AstNode::Tag::Assign:
            return lower_assign(node);
        case AstNode::Tag::Unary:
            return lower_unary(node);
        case AstNode::Tag::Call:
            return lower_call(node);
        case AstNode::Tag::Paren:
            return lower_expr(ast_.data(node).lhs);
        default:
            throw LoweringError(std::string("unsupported expression in CIR lowering: ") +
                                ast::tagName(ast_.tag(node)));
        }
    }

    InstRef Lowerer::lower_literal(AstNode::NIndex node)
    {
        const std::string_view text = ast_.tokenText(ast_.mainToken(node));
        switch (ast_.tag(node))
        {
        case AstNode::Tag::IntLit:
            return builder_.int_lit(parse_integer(text), src_loc(node));
        case AstNode::Tag::FloatLit:
        {
            double value = 0.0;
            const auto parsed = std::from_chars(
                text.data(), text.data() + text.size(), value,
                std::chars_format::general);
            if (parsed.ec != std::errc{} ||
                parsed.ptr != text.data() + text.size())
            {
                throw LoweringError("invalid floating-point literal during CIR lowering");
            }
            return builder_.float_lit(value, src_loc(node));
        }
        case AstNode::Tag::StringLit:
            return builder_.string_lit(decode_quoted(text, '"'), src_loc(node));
        case AstNode::Tag::CharLit:
        {
            const std::string value = decode_quoted(text, '\'');
            if (value.size() != 1)
            {
                throw LoweringError("CIR lowering requires single-byte character literals");
            }
            return builder_.char_lit(
                static_cast<unsigned char>(value.front()), src_loc(node));
        }
        case AstNode::Tag::BoolLit:
            return builder_.bool_lit(text == "true", src_loc(node));
        case AstNode::Tag::NullLit:
            return builder_.null_lit(src_loc(node));
        default:
            throw LoweringError("invalid literal node in AST");
        }
    }

    InstRef Lowerer::lower_binary(AstNode::NIndex node)
    {
        const auto &data = ast_.data(node).node_and_node;
        return builder_.bin_op(binary_tag(ast_.token(ast_.mainToken(node)).tag),
                               lower_expr(data.lhs), lower_expr(data.rhs),
                               src_loc(node));
    }

    InstRef Lowerer::lower_unary(AstNode::NIndex node)
    {
        const TokenTag op = ast_.token(ast_.mainToken(node)).tag;
        Inst::Tag cir_op;
        switch (op)
        {
        case TokenTag::T_MINUS:
            cir_op = Inst::Tag::neg;
            break;
        case TokenTag::T_NOT:
            cir_op = Inst::Tag::not_;
            break;
        case TokenTag::T_BITNOT:
            cir_op = Inst::Tag::bit_not;
            break;
        default:
            throw LoweringError("unsupported unary operator in CIR lowering");
        }
        return builder_.unary_op(cir_op, lower_expr(ast_.data(node).lhs),
                                 src_loc(node));
    }

    InstRef Lowerer::lower_call(AstNode::NIndex node)
    {
        const auto &call = ast_.data(node).call;
        const InstRef callee = lower_expr(call.callee);
        std::vector<InstRef> args;
        args.reserve(call.arg_count);
        for (uint32_t index = 0; index < call.arg_count; ++index)
        {
            args.push_back(lower_expr(ast_.extra_data[call.args + index]));
        }
        return builder_.call(callee, args, src_loc(node));
    }

    InstRef Lowerer::lower_identifier(AstNode::NIndex node)
    {
        const InstRef variable = get_var(node);
        if (variable.valid())
        {
            return builder_.load(variable, src_loc(node));
        }
        return builder_.symbol(ast_.tokenText(ast_.mainToken(node)),
                               src_loc(node));
    }

    LazySrcLoc Lowerer::src_loc(AstNode::NIndex node) const
    {
        return LazySrcLoc::byte_abs(ast_.span(node).start_offset);
    }

    InstRef Lowerer::get_var(AstNode::NIndex ident_node) const
    {
        return lookup_var(ast_.tokenText(ast_.mainToken(ident_node)));
    }

    InstRef Lowerer::lookup_var(std::string_view name) const
    {
        for (auto scope = scopes_.rbegin(); scope != scopes_.rend(); ++scope)
        {
            const auto found = scope->find(std::string(name));
            if (found != scope->end())
            {
                return found->second;
            }
        }
        return InstRef::invalid();
    }

    std::string_view Lowerer::type_name(AstNode::NIndex type_node) const
    {
        if (type_node == AstNode::NNull)
        {
            return {};
        }
        return ast_.tokenText(ast_.mainToken(type_node));
    }

} // namespace cora::cir
