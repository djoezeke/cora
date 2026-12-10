/**
 * @file Lowering.cpp
 * @brief Implements the source-to-CIR lowering pass.
 *
 * The pass walks the AST in source order, interns canonical types, emits
 * packed instructions, and records lazy source locations. Structured control
 * flow is lowered into blocks and branches with forward references patched
 * once loop exits are known. No semantic analysis is performed: unknown
 * identifiers become symbol references, and unsupported constructs either
 * degrade to unresolved symbols or raise `LoweringError`.
 */

#include <Cora/CIR/Lowering.h>

#include <Cora/Support/InternPool.h>
#include <Cora/Support/LiteralParser.h>

#include <array>
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>
#include <utility>
namespace cora::cir
{
    namespace
    {
        using AstNode = ast::Node; ///< Short alias for AST node indices/tags.
        using TokenTag = cora::Token::Tag; ///< Short alias for lexer token tags.

        /**
         * @brief Maps a binary token to its CIR opcode.
         *
         * @param[in] tag Binary operator token.
         * @return Corresponding binary CIR opcode.
         * @throws LoweringError When the token has no binary CIR form.
         */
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

        /**
         * @brief Maps a compound-assignment token to its binary CIR opcode.
         *
         * @param[in] tag Compound-assignment token.
         * @return Binary CIR opcode applied before the store.
         * @throws LoweringError When the token has no compound form.
         */
        [[nodiscard]] Inst::Tag compound_binary_tag(TokenTag tag)
        {
            switch (tag)
            {
            case TokenTag::T_PLUSEQ:
                return Inst::Tag::add;
            case TokenTag::T_MINUSEQ:
                return Inst::Tag::sub;
            case TokenTag::T_MULEQ:
                return Inst::Tag::mul;
            case TokenTag::T_DIVEQ:
                return Inst::Tag::div;
            case TokenTag::T_MODEQ:
                return Inst::Tag::mod;
            case TokenTag::T_ANDEQ:
                return Inst::Tag::bit_and;
            case TokenTag::T_OREQ:
                return Inst::Tag::bit_or;
            case TokenTag::T_XOREQ:
                return Inst::Tag::bit_xor;
            case TokenTag::T_SHLEQ:
                return Inst::Tag::shl;
            case TokenTag::T_SHREQ:
                return Inst::Tag::shr;
            default:
                throw LoweringError("unsupported compound assignment in CIR lowering");
            }
        }

        /**
         * @brief Returns true when `tag` denotes a literal AST node.
         *
         * @param[in] tag AST node tag.
         * @return True for integer, float, string, character, boolean, and
         *         null literals.
         */
        [[nodiscard]] bool is_literal_node(AstNode::Tag tag) noexcept
        {
            switch (tag)
            {
            case AstNode::Tag::IntLit:
            case AstNode::Tag::FloatLit:
            case AstNode::Tag::StringLit:
            case AstNode::Tag::CharLit:
            case AstNode::Tag::BoolLit:
            case AstNode::Tag::NullLit:
                return true;
            default:
                return false;
            }
        }

        /**
         * @brief Returns true when an integer literal fits its target type.
         *
         * Unsuffixed literals target `i64`. Suffixed literals are checked
         * against the declared width and signedness, with one extra negative
         * value allowed for two's-complement minima. Because CIR payloads are
         * signed 64-bit values, positive `u64` literals above `INT64_MAX` are
         * rejected even though the type itself could represent them.
         *
         * @param[in] literal Parsed integer literal.
         * @param[in] negative True when unary minus makes the value negative.
         * @return True when the magnitude is representable in the target.
         */
        [[nodiscard]] bool integer_literal_fits(
            const support::IntegerLiteral &literal, bool negative) noexcept
        {
            constexpr std::uint64_t sign_bit = std::uint64_t{1} << 63;
            const unsigned width = literal.bit_width == 0 ? 64 : literal.bit_width;
            if (!literal.has_suffix)
            {
                return negative ? literal.value <= sign_bit
                                : literal.value < sign_bit;
            }
            if (width >= 64)
            {
                if (!literal.is_signed)
                {
                    // CIR stores the payload as int64_t.
                    return negative ? literal.value == 0
                                    : literal.value < sign_bit;
                }
                return negative ? literal.value <= sign_bit
                                : literal.value < sign_bit;
            }

            const std::uint64_t maximum =
                literal.is_signed ? (std::uint64_t{1} << (width - 1)) - 1
                                  : (std::uint64_t{1} << width) - 1;
            if (negative)
            {
                if (!literal.is_signed)
                {
                    return literal.value == 0;
                }
                return literal.value <= maximum + 1;
            }
            return literal.value <= maximum;
        }

        /**
         * @brief Returns true when a type kind participates in numeric
         *        promotion and arithmetic.
         *
         * @param[in] kind Type classification.
         * @return True for signed, unsigned, and floating types.
         */
        [[nodiscard]] bool is_numeric_kind(TypeKind kind) noexcept
        {
            return kind == TypeKind::Int || kind == TypeKind::UInt ||
                   kind == TypeKind::Float || kind == TypeKind::Char;
        }

        /**
         * @brief Returns true when `tag` is a comparison opcode.
         *
         * @param[in] tag CIR opcode.
         * @return True for equality, ordering, and inequality comparisons.
         */
        [[nodiscard]] bool is_comparison(Inst::Tag tag) noexcept
        {
            switch (tag)
            {
            case Inst::Tag::eq:
            case Inst::Tag::neq:
            case Inst::Tag::lt:
            case Inst::Tag::lte:
            case Inst::Tag::gt:
            case Inst::Tag::gte:
                return true;
            default:
                return false;
            }
        }
    } // namespace

    Lowerer::Lowerer(const ast::AST &ast, CIR &cir, support::InternPool *pool)
        : ast_(ast), cir_(cir), builder_(cir_), pool_(pool)
    {
    }

    // =======================================================================
    // Top-level lowering
    // =======================================================================
    void Lowerer::lower()
    {
        if (ast_.root == AstNode::NNull ||
            ast_.tag(ast_.root) != AstNode::Tag::Root)
        {
            throw LoweringError("cannot lower an AST without a root node");
        }

        cir_.clear();
        scopes_.clear();
        loops_.clear();
        fn_types_.clear();
        structs_.clear();

        const auto &root = ast_.data(ast_.root);
        const ast::IndexList declarations =
            ast_.extra(root.extra_data.at, root.extra_data.count);

        // Pass 1: register every struct so later type resolution can refer to
        // complete struct definitions, including recursive pointer fields.
        for (const AstNode::NIndex declaration : declarations)
        {
            if (ast_.tag(declaration) == AstNode::Tag::StructDecl)
            {
                register_struct(declaration);
            }
        }

        // Pass 2: predeclare function signatures so calls can be typed and
        // forward references resolve to symbol IDs.
        for (const AstNode::NIndex declaration : declarations)
        {
            if (ast_.tag(declaration) == AstNode::Tag::FnDecl)
            {
                const std::string_view name =
                    ast_.tokenText(ast_.mainToken(declaration));
                if (!name.empty())
                {
                    fn_types_[std::string(name)] =
                        build_function_type(declaration);
                }
            }
            else if (ast_.tag(declaration) == AstNode::Tag::StructDecl)
            {
                const std::string_view struct_name =
                    ast_.tokenText(ast_.mainToken(declaration));
                auto found = structs_.find(std::string(struct_name));
                if (found == structs_.end())
                {
                    continue;
                }
                const auto &data = ast_.data(declaration).extra_data;
                const ast::IndexList members =
                    ast_.extra(data.at, data.count);
                for (const AstNode::NIndex member : members)
                {
                    if (ast_.tag(member) != AstNode::Tag::FnDecl)
                    {
                        continue;
                    }
                    const std::string_view method_name =
                        ast_.tokenText(ast_.mainToken(member));
                    if (!method_name.empty())
                    {
                        found->second.methods[std::string(method_name)] =
                            build_function_type(member);
                    }
                }
            }
        }

        // Pass 3: emit struct type records and lower bodies.
        for (const AstNode::NIndex declaration : declarations)
        {
            switch (ast_.tag(declaration))
            {
            case AstNode::Tag::StructDecl:
            {
                emit_struct(declaration);
                const std::string_view struct_name =
                    ast_.tokenText(ast_.mainToken(declaration));
                auto found = structs_.find(std::string(struct_name));
                if (found == structs_.end())
                {
                    break;
                }
                const auto &data = ast_.data(declaration).extra_data;
                const ast::IndexList members =
                    ast_.extra(data.at, data.count);
                for (const AstNode::NIndex member : members)
                {
                    if (ast_.tag(member) != AstNode::Tag::FnDecl ||
                        ast_.data(member).fn_decl.body == AstNode::NNull)
                    {
                        continue;
                    }
                    const std::string_view method_name =
                        ast_.tokenText(ast_.mainToken(member));
                    uint32_t fn_type = 0;
                    const auto method =
                        found->second.methods.find(std::string(method_name));
                    if (method != found->second.methods.end())
                    {
                        fn_type = method->second;
                    }
                    lower_fn_decl(member, fn_type);
                }
                break;
            }
            case AstNode::Tag::FnDecl:
            {
                if (ast_.data(declaration).fn_decl.body == AstNode::NNull)
                {
                    break; // prototype
                }
                const std::string_view name =
                    ast_.tokenText(ast_.mainToken(declaration));
                uint32_t fn_type = 0;
                const auto found = fn_types_.find(std::string(name));
                if (found != fn_types_.end())
                {
                    fn_type = found->second;
                }
                lower_fn_decl(declaration, fn_type);
                break;
            }
            case AstNode::Tag::ImportDecl:
            case AstNode::Tag::TypeDecl:
                break;
            default:
                throw LoweringError(
                    std::string("unsupported top-level declaration in CIR "
                                "lowering: ") +
                    ast::tagName(ast_.tag(declaration)));
            }
        }
    }

    void Lowerer::register_struct(AstNode::NIndex node)
    {
        const std::string_view name = ast_.tokenText(ast_.mainToken(node));
        if (name.empty())
        {
            throw LoweringError("struct declaration has no name");
        }

        // Intern a placeholder first so self-referential fields can resolve.
        TypeInfo placeholder;
        placeholder.kind = TypeKind::Struct;
        placeholder.display = std::string(name);
        const uint32_t type_id = cir_.intern_type(placeholder);

        StructInfo info;
        info.type_id = type_id;
        structs_[std::string(name)] = std::move(info);

        TypeInfo definition;
        definition.kind = TypeKind::Struct;
        definition.display = std::string(name);

        const auto &data = ast_.data(node).extra_data;
        const ast::IndexList members = ast_.extra(data.at, data.count);
        uint32_t ordinal = 0;
        for (const AstNode::NIndex member : members)
        {
            if (ast_.tag(member) != AstNode::Tag::FieldDecl)
            {
                continue;
            }
            const std::string_view field_name =
                ast_.tokenText(ast_.mainToken(member));
            if (field_name.empty())
            {
                throw LoweringError("struct field has no name");
            }
            const uint32_t field_type =
                resolve_type(ast_.data(member).let_decl.type);
            FieldInfo field;
            field.name = std::string(field_name);
            field.type = field_type;
            field.offset = ordinal++;
            definition.fields.push_back(std::move(field));
        }

        if (type_id >= cir_.type_table.size())
        {
            throw LoweringError("struct type registration failed");
        }
        cir_.type_table[type_id] = std::move(definition);

        StructInfo &stored = structs_[std::string(name)];
        stored.type_id = type_id;
        const TypeInfo &complete = cir_.type_info(type_id);
        stored.field_names.reserve(complete.fields.size());
        stored.field_types.reserve(complete.fields.size());
        for (std::size_t index = 0; index < complete.fields.size(); ++index)
        {
            const FieldInfo &field = complete.fields[index];
            stored.field_names.push_back(field.name);
            stored.field_types.push_back(field.type);
            stored.field_index[field.name] = static_cast<uint32_t>(index);
        }
    }

    void Lowerer::emit_struct(AstNode::NIndex node)
    {
        const std::string_view name = ast_.tokenText(ast_.mainToken(node));
        const auto found = structs_.find(std::string(name));
        if (found == structs_.end())
        {
            return;
        }

        std::vector<std::string> field_names;
        std::vector<std::string> field_types;
        const auto &data = ast_.data(node).extra_data;
        const ast::IndexList members = ast_.extra(data.at, data.count);
        for (const AstNode::NIndex member : members)
        {
            if (ast_.tag(member) != AstNode::Tag::FieldDecl)
            {
                continue;
            }
            field_names.emplace_back(ast_.tokenText(ast_.mainToken(member)));
            field_types.push_back(
                type_name(ast_.data(member).let_decl.type));
        }

        std::vector<StructFieldDef> definitions;
        definitions.reserve(field_names.size());
        for (std::size_t index = 0; index < field_names.size(); ++index)
        {
            definitions.push_back(
                StructFieldDef{field_names[index], field_types[index]});
        }

        const InstRef record =
            builder_.struct_type(name, definitions, src_loc(node));
        set_type(record, found->second.type_id);
    }

    uint32_t Lowerer::build_function_type(AstNode::NIndex fn_node)
    {
        TypeInfo info;
        info.kind = TypeKind::Function;
        const ast::IndexList params = ast_.parameters(fn_node);
        info.params.reserve(params.size());
        for (const AstNode::NIndex param_node : params)
        {
            const AstNode &param = ast_.node(param_node);
            info.params.push_back(resolve_type(param.data.param.type));
        }
        info.result = resolve_type(ast_.returnType(fn_node));
        if (info.result == 0)
        {
            info.result = void_type();
        }
        return cir_.intern_type(info);
    }

    void Lowerer::lower_fn_decl(AstNode::NIndex fn_node, uint32_t fn_type)
    {
        const AstNode &fn = ast_.node(fn_node);
        const std::string_view name = ast_.tokenText(fn.main_token);
        if (name.empty() || fn.data.fn_decl.body == AstNode::NNull)
        {
            throw LoweringError(
                "CIR lowering requires a named function with a body");
        }

        scopes_.clear();
        loops_.clear();
        scopes_.emplace_back();

        current_return_type_ = resolve_type(ast_.returnType(fn_node));
        if (current_return_type_ == 0)
        {
            current_return_type_ = void_type();
        }
        const TypeKind return_kind = cir_.type_info(current_return_type_).kind;
        current_fn_returns_value_ =
            return_kind != TypeKind::Void && return_kind != TypeKind::Unknown &&
            return_kind != TypeKind::Invalid;

        std::vector<InstRef> params;
        std::vector<InstRef> parameter_stores;
        const ast::IndexList ast_params = ast_.parameters(fn_node);
        params.reserve(ast_params.size());
        parameter_stores.reserve(ast_params.size());
        for (const AstNode::NIndex param_node : ast_params)
        {
            const AstNode &param = ast_.node(param_node);
            const std::string_view param_name =
                ast_.tokenText(param.main_token);
            if (param_name.empty())
            {
                throw LoweringError(
                    "CIR lowering requires named function parameters");
            }
            const uint32_t param_type = resolve_type(param.data.param.type);
            const std::string spelling =
                param_type == 0
                    ? type_name(param.data.param.type)
                    : std::string(cir_.type_display(param_type));

            const InstRef param_ref = builder_.param(param_name, spelling,
                                                     src_loc(param_node));
            set_type(param_ref, param_type);
            const InstRef slot = builder_.alloca_slot(param_name, spelling,
                                                      src_loc(param_node));
            set_type(slot, param_type, true);
            parameter_stores.push_back(
                builder_.store(slot, param_ref, src_loc(param_node)));
            scopes_.back().emplace(std::string(param_name), slot);
            params.push_back(param_ref);
        }

        const InstRef body = lower_block(fn.data.fn_decl.body);
        parameter_stores.push_back(body);
        const InstRef complete_body =
            make_block(std::move(parameter_stores), fn_node);

        const InstRef function_ref = builder_.function(
            name, type_name(ast_.returnType(fn_node)), params, complete_body,
            src_loc(fn_node));
        set_type(function_ref, fn_type);

        scopes_.clear();
        loops_.clear();
        current_return_type_ = 0;
        current_fn_returns_value_ = false;
    }

    // =======================================================================
    // Statements
    // =======================================================================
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
        case AstNode::Tag::While:
            return lower_while(node);
        case AstNode::Tag::ForC:
            return lower_for(node);
        case AstNode::Tag::ForRange:
            return lower_for_range(node);
        case AstNode::Tag::Break:
            return lower_break(node);
        case AstNode::Tag::Continue:
            return lower_continue(node);
        case AstNode::Tag::Defer:
            return lower_defer(node);
        default:
            throw LoweringError(
                std::string("unsupported statement in CIR lowering: ") +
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
        std::vector<AstNode::NIndex> deferred;
        body.reserve(data.count);
        for (uint32_t index = 0; index < data.count; ++index)
        {
            const AstNode::NIndex statement =
                ast_.extra_data[data.at + index];
            if (ast_.tag(statement) == AstNode::Tag::Defer)
            {
                deferred.push_back(statement);
                continue;
            }
            body.push_back(lower_stmt(statement));
        }
        // Defers run in reverse declaration order at scope exit.
        for (auto entry = deferred.rbegin(); entry != deferred.rend(); ++entry)
        {
            body.push_back(lower_defer(*entry));
        }
        scopes_.pop_back();
        return make_block(std::move(body), node);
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
        return make_block({statement}, node);
    }

    InstRef Lowerer::lower_let(AstNode::NIndex node)
    {
        const AstNode &decl = ast_.node(node);
        const std::string_view name = ast_.tokenText(decl.main_token);
        if (name.empty())
        {
            throw LoweringError("local declaration has no name");
        }

        const uint32_t declared_type = resolve_type(decl.data.let_decl.type);
        InstRef value = InstRef::invalid();
        uint32_t value_type = 0;
        if (decl.data.let_decl.init != AstNode::NNull)
        {
            value = lower_expr(decl.data.let_decl.init);
            value_type = type_of(value);
        }

        uint32_t final_type = declared_type != 0 ? declared_type : value_type;
        const std::string spelling =
            final_type != 0
                ? std::string(cir_.type_display(final_type))
                : type_name(decl.data.let_decl.type);

        const InstRef slot = builder_.alloca_slot(name, spelling,
                                                  src_loc(node));
        set_type(slot, final_type, true);

        InstRef result = slot;
        if (value.valid())
        {
            if (declared_type != 0)
            {
                value = coerce_value(value, decl.data.let_decl.init,
                                     declared_type, src_loc(node));
            }
            result = builder_.store(slot, value, src_loc(node));
        }

        if (scopes_.empty())
        {
            scopes_.emplace_back();
        }
        scopes_.back().insert_or_assign(std::string(name), slot);
        return result;
    }

    InstRef Lowerer::lower_assign(AstNode::NIndex node)
    {
        const AstNode &assignment = ast_.node(node);
        const AstNode::NIndex lhs = assignment.data.node_and_node.lhs;
        const AstNode::NIndex rhs = assignment.data.node_and_node.rhs;
        const InstRef place = lower_place(lhs);
        const uint32_t place_type = type_of(place);

        const TokenTag op = ast_.token(assignment.main_token).tag;
        InstRef value = lower_expr(rhs);
        if (op != TokenTag::T_ASSIGN)
        {
            const Inst::Tag binary = compound_binary_tag(op);
            InstRef current = builder_.load(place, src_loc(lhs));
            set_type(current, place_type);
            uint32_t result_type = place_type != 0 ? place_type : type_of(value);
            if (place_type != 0)
            {
                value = coerce_value(value, rhs, place_type, src_loc(node));
            }
            value = builder_.bin_op(binary, current, value, src_loc(node));
            set_type(value, result_type);
        }
        else
        {
            value = coerce_value(value, rhs, place_type, src_loc(node));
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

        const InstRef condition =
            coerce_condition(lower_expr(condition_node), condition_node);
        const InstRef then_block = lower_body(then_node);
        const InstRef else_block = lower_body(else_node);
        return builder_.condbr(condition, then_block, else_block,
                               src_loc(node));
    }

    InstRef Lowerer::lower_while(AstNode::NIndex node)
    {
        const auto &loop = ast_.data(node).cond_then;
        const InstRef condition =
            coerce_condition(lower_expr(loop.cond), loop.cond);

        loops_.emplace_back();
        const InstRef body = lower_body(loop.then_body);
        const InstRef exit_block = make_block({}, node,
                                              TerminatorKind::Fallthrough);
        const InstRef branch =
            builder_.condbr(condition, body, exit_block, src_loc(node));
        const InstRef loop_ref =
            builder_.loop(std::array<InstRef, 2>{condition, branch},
                          src_loc(node));

        BlockInfo info;
        info.terminator = TerminatorKind::CondBranch;
        info.successors = {body.index, exit_block.index};
        cir_.set_block_info(loop_ref, std::move(info));

        for (const InstRef site : loops_.back().break_sites)
        {
            cir_.patch(site, Inst::Tag::br, exit_block.index);
        }
        for (const InstRef site : loops_.back().continue_sites)
        {
            cir_.patch(site, Inst::Tag::br, loop_ref.index);
        }
        loops_.pop_back();
        return loop_ref;
    }

    InstRef Lowerer::lower_for(AstNode::NIndex node)
    {
        const auto &loop = ast_.data(node).for_c;
        const ast::IndexList parts =
            ast_.extra(loop.parts, loop.part_count);
        if (parts.size() != 3)
        {
            throw LoweringError(
                "C-style for loop must contain init, condition, and step parts");
        }

        scopes_.emplace_back();
        std::vector<InstRef> outer_body;
        const AstNode::NIndex init_node = parts[0];
        if (init_node != AstNode::NNull)
        {
            outer_body.push_back(lower_stmt(init_node));
        }

        const AstNode::NIndex condition_node = parts[1];
        const InstRef condition =
            condition_node == AstNode::NNull
                ? builder_.bool_lit(true, src_loc(node))
                : coerce_condition(lower_expr(condition_node),
                                   condition_node);
        if (condition_node == AstNode::NNull)
        {
            set_type(condition, bool_type());
        }

        const AstNode::NIndex body_node = loop.body;
        const AstNode::NIndex step_node = parts[2];

        loops_.emplace_back();
        std::vector<InstRef> iteration;
        if (ast_.tag(body_node) == AstNode::Tag::Block)
        {
            scopes_.emplace_back();
            const auto &block = ast_.data(body_node).extra_data;
            const ast::IndexList statements =
                ast_.extra(block.at, block.count);
            iteration.reserve(statements.size() + 1);
            for (const AstNode::NIndex statement : statements)
            {
                if (ast_.tag(statement) == AstNode::Tag::Defer)
                {
                    continue;
                }
                iteration.push_back(lower_stmt(statement));
            }
            scopes_.pop_back();
        }
        else if (body_node != AstNode::NNull)
        {
            iteration.push_back(lower_stmt(body_node));
        }

        // The step runs after the body and before the next condition check,
        // so `continue` must branch to it rather than to the loop header.
        InstRef step_block = InstRef::invalid();
        InstRef step_back_edge = InstRef::invalid();
        if (step_node != AstNode::NNull)
        {
            std::vector<InstRef> step_body;
            step_body.push_back(
                ast_.tag(step_node) == AstNode::Tag::Assign
                    ? lower_assign(step_node)
                    : lower_expr(step_node));
            step_back_edge = builder_.br_forward(src_loc(node));
            step_body.push_back(step_back_edge);
            step_block = make_block(std::move(step_body), step_node);
            iteration.push_back(builder_.br(step_block, src_loc(node)));
        }
        else
        {
            step_back_edge = builder_.br_forward(src_loc(node));
            iteration.push_back(step_back_edge);
        }

        const InstRef iteration_block =
            make_block(std::move(iteration), body_node);
        const InstRef exit_block = make_block({}, node,
                                              TerminatorKind::Fallthrough);
        const InstRef branch = builder_.condbr(condition, iteration_block,
                                               exit_block, src_loc(node));
        const InstRef loop_ref =
            builder_.loop(std::array<InstRef, 2>{condition, branch},
                          src_loc(node));

        BlockInfo info;
        info.terminator = TerminatorKind::CondBranch;
        info.successors = {iteration_block.index, exit_block.index};
        cir_.set_block_info(loop_ref, std::move(info));

        cir_.patch(step_back_edge, Inst::Tag::br, loop_ref.index);
        for (const InstRef site : loops_.back().break_sites)
        {
            cir_.patch(site, Inst::Tag::br, exit_block.index);
        }
        for (const InstRef site : loops_.back().continue_sites)
        {
            cir_.patch(site, Inst::Tag::br,
                       step_block.valid() ? step_block.index
                                          : loop_ref.index);
        }
        loops_.pop_back();

        outer_body.push_back(loop_ref);
        const InstRef result = make_block(std::move(outer_body), node);
        scopes_.pop_back();
        return result;
    }

    InstRef Lowerer::lower_for_range(AstNode::NIndex node)
    {
        const auto &range = ast_.data(node).for_range;
        scopes_.emplace_back();

        // Resolve the iterable to a place so `len` and `index` can inspect it.
        InstRef iterable_place = try_lower_place(range.iterable);
        uint32_t iterable_type = 0;
        if (iterable_place.valid())
        {
            iterable_type = type_of(iterable_place);
        }
        else
        {
            const InstRef value = lower_expr(range.iterable);
            iterable_type = type_of(value);
            iterable_place =
                materialize_place(value, range.iterable, iterable_type);
        }

        uint32_t element_type = 0;
        const TypeInfo &iterable_info = cir_.type_info(iterable_type);
        if (iterable_info.kind == TypeKind::Array ||
            iterable_info.kind == TypeKind::Slice ||
            iterable_info.kind == TypeKind::Pointer)
        {
            element_type = iterable_info.element;
        }

        const uint32_t usize = usize_type();
        const InstRef index_slot =
            builder_.alloca_slot("$index", "usize", src_loc(node));
        set_type(index_slot, usize, true);
        const InstRef zero = builder_.int_lit(0, src_loc(node));
        set_type(zero, usize);
        (void)builder_.store(index_slot, zero, src_loc(node));

        std::string binding_name = "$item";
        if (range.binding != AstNode::NNull &&
            ast_.tag(range.binding) == AstNode::Tag::LetDecl)
        {
            const std::string_view name =
                ast_.tokenText(ast_.mainToken(range.binding));
            if (!name.empty())
            {
                binding_name = std::string(name);
            }
        }
        const std::string element_spelling =
            element_type == 0
                ? std::string("unknown")
                : std::string(cir_.type_display(element_type));
        const InstRef item_slot = builder_.alloca_slot(
            binding_name, element_spelling, src_loc(node));
        set_type(item_slot, element_type, true);
        scopes_.back().insert_or_assign(binding_name, item_slot);

        const InstRef index_value = builder_.load(index_slot, src_loc(node));
        set_type(index_value, usize);
        const InstRef length = builder_.len(iterable_place, src_loc(node));
        set_type(length, usize);
        const InstRef condition =
            builder_.bin_op(Inst::Tag::lt, index_value, length, src_loc(node));
        set_type(condition, bool_type());

        loops_.emplace_back();
        std::vector<InstRef> iteration;

        const InstRef element_index =
            builder_.load(index_slot, src_loc(node));
        set_type(element_index, usize);
        const InstRef element_place =
            builder_.index(iterable_place, element_index, src_loc(node));
        set_type(element_place, element_type, true);
        const InstRef element =
            builder_.load(element_place, src_loc(node));
        set_type(element, element_type);
        iteration.push_back(
            builder_.store(item_slot, element, src_loc(node)));

        if (ast_.tag(range.body) == AstNode::Tag::Block)
        {
            scopes_.emplace_back();
            const auto &block = ast_.data(range.body).extra_data;
            const ast::IndexList statements =
                ast_.extra(block.at, block.count);
            for (const AstNode::NIndex statement : statements)
            {
                if (ast_.tag(statement) == AstNode::Tag::Defer)
                {
                    continue;
                }
                iteration.push_back(lower_stmt(statement));
            }
            scopes_.pop_back();
        }
        else if (range.body != AstNode::NNull)
        {
            iteration.push_back(lower_stmt(range.body));
        }

        const InstRef step_index =
            builder_.load(index_slot, src_loc(node));
        set_type(step_index, usize);
        const InstRef one = builder_.int_lit(1, src_loc(node));
        set_type(one, usize);
        const InstRef next =
            builder_.bin_op(Inst::Tag::add, step_index, one, src_loc(node));
        set_type(next, usize);
        std::vector<InstRef> step_body;
        step_body.push_back(builder_.store(index_slot, next, src_loc(node)));
        const InstRef step_back_edge = builder_.br_forward(src_loc(node));
        step_body.push_back(step_back_edge);
        const InstRef step_block = make_block(std::move(step_body), node);
        iteration.push_back(builder_.br(step_block, src_loc(node)));

        const InstRef iteration_block =
            make_block(std::move(iteration), range.body);
        const InstRef exit_block = make_block({}, node,
                                              TerminatorKind::Fallthrough);
        const InstRef branch = builder_.condbr(condition, iteration_block,
                                               exit_block, src_loc(node));
        const InstRef loop_ref =
            builder_.loop(std::array<InstRef, 2>{condition, branch},
                          src_loc(node));

        BlockInfo info;
        info.terminator = TerminatorKind::CondBranch;
        info.successors = {iteration_block.index, exit_block.index};
        cir_.set_block_info(loop_ref, std::move(info));

        cir_.patch(step_back_edge, Inst::Tag::br, loop_ref.index);
        for (const InstRef site : loops_.back().break_sites)
        {
            cir_.patch(site, Inst::Tag::br, exit_block.index);
        }
        for (const InstRef site : loops_.back().continue_sites)
        {
            cir_.patch(site, Inst::Tag::br, step_block.index);
        }
        loops_.pop_back();
        scopes_.pop_back();
        return loop_ref;
    }

    InstRef Lowerer::lower_return(AstNode::NIndex node)
    {
        const AstNode::NIndex value_node = ast_.data(node).lhs;
        InstRef value = InstRef::invalid();
        if (value_node != AstNode::NNull)
        {
            value = lower_expr(value_node);
            if (current_return_type_ != 0)
            {
                value = coerce_value(value, value_node,
                                     current_return_type_, src_loc(node));
            }
        }

        const InstRef ret = builder_.ret(value, src_loc(node));
        if (value.valid())
        {
            set_type(ret, type_of(value));
        }
        else
        {
            set_type(ret, void_type());
        }
        return ret;
    }

    InstRef Lowerer::lower_break(AstNode::NIndex node)
    {
        if (loops_.empty())
        {
            throw LoweringError("break statement outside of a loop");
        }
        const InstRef site = builder_.br_forward(src_loc(node));
        loops_.back().break_sites.push_back(site);
        return site;
    }

    InstRef Lowerer::lower_continue(AstNode::NIndex node)
    {
        if (loops_.empty())
        {
            throw LoweringError("continue statement outside of a loop");
        }
        const InstRef site = builder_.br_forward(src_loc(node));
        loops_.back().continue_sites.push_back(site);
        return site;
    }

    InstRef Lowerer::lower_defer(AstNode::NIndex node)
    {
        const AstNode::NIndex body = ast_.data(node).lhs;
        if (body == AstNode::NNull)
        {
            return make_block({}, node);
        }
        if (ast_.tag(body) == AstNode::Tag::Block)
        {
            return lower_block(body);
        }
        return lower_body(body);
    }

    // =======================================================================
    // Expressions
    // =======================================================================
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
        case AstNode::Tag::StructInit:
            return lower_struct_init(node);
        case AstNode::Tag::ArrayInit:
            return lower_array_init(node);
        case AstNode::Tag::FieldAccess:
        {
            const InstRef place = lower_field_place(node);
            const InstRef value = builder_.load(place, src_loc(node));
            set_type(value, type_of(place));
            return value;
        }
        case AstNode::Tag::IndexExpr:
        {
            const InstRef place = lower_index_place(node);
            const InstRef value = builder_.load(place, src_loc(node));
            set_type(value, type_of(place));
            return value;
        }
        default:
            throw LoweringError(
                std::string("unsupported expression in CIR lowering: ") +
                ast::tagName(ast_.tag(node)));
        }
    }

    InstRef Lowerer::lower_literal(AstNode::NIndex node, bool negate)
    {
        const std::string_view text = ast_.tokenText(ast_.mainToken(node));
        support::LiteralError literal_error;
        switch (ast_.tag(node))
        {
        case AstNode::Tag::IntLit:
        {
            const auto literal = support::parse_integer_literal(text,
                                                                &literal_error);
            if (!literal)
            {
                throw LoweringError("invalid integer literal during CIR lowering: " +
                                    literal_error.message);
            }
            const bool negative = literal->negative != negate;
            if (!integer_literal_fits(*literal, negative))
            {
                throw LoweringError(
                    "integer literal " + std::string(text) +
                    " is out of range for type " +
                    (literal->has_suffix ? literal->suffix : std::string("i64")));
            }
            int64_t value = 0;
            if (negative)
            {
                if (literal->value == (std::uint64_t{1} << 63))
                {
                    value = std::numeric_limits<int64_t>::min();
                }
                else
                {
                    value = -static_cast<int64_t>(literal->value);
                }
            }
            else
            {
                value = static_cast<int64_t>(literal->value);
            }
            const InstRef ref = builder_.int_lit(value, src_loc(node));
            set_type(ref, literal->has_suffix
                              ? cir_.intern_type(literal->suffix)
                              : cir_.intern_type("i64"));
            return ref;
        }
        case AstNode::Tag::FloatLit:
        {
            const auto literal =
                support::parse_float_literal(text, &literal_error);
            if (!literal)
            {
                throw LoweringError(
                    "invalid floating-point literal during CIR lowering: " +
                    literal_error.message);
            }
            const InstRef ref =
                builder_.float_lit(literal->value, src_loc(node));
            set_type(ref, literal->has_suffix
                              ? cir_.intern_type(literal->suffix)
                              : cir_.intern_type("f64"));
            return ref;
        }
        case AstNode::Tag::StringLit:
        {
            const auto value =
                support::decode_string_literal(text, &literal_error);
            if (!value)
            {
                throw LoweringError(
                    "invalid string literal during CIR lowering: " +
                    literal_error.message);
            }
            const InstRef ref =
                builder_.string_lit(*value, src_loc(node));
            set_type(ref, cir_.intern_type("string"));
            return ref;
        }
        case AstNode::Tag::CharLit:
        {
            const auto value =
                support::decode_char_literal(text, &literal_error);
            if (!value)
            {
                throw LoweringError(
                    "invalid character literal during CIR lowering: " +
                    literal_error.message);
            }
            const InstRef ref =
                builder_.char_lit(static_cast<uint32_t>(*value),
                                  src_loc(node));
            set_type(ref, cir_.intern_type("char"));
            return ref;
        }
        case AstNode::Tag::BoolLit:
        {
            const InstRef ref =
                builder_.bool_lit(text == "true", src_loc(node));
            set_type(ref, bool_type());
            return ref;
        }
        case AstNode::Tag::NullLit:
        {
            const InstRef ref = builder_.null_lit(src_loc(node));
            set_type(ref, cir_.intern_type("null"));
            return ref;
        }
        default:
            throw LoweringError("invalid literal node in AST");
        }
    }

    InstRef Lowerer::lower_binary(AstNode::NIndex node)
    {
        const auto &data = ast_.data(node).node_and_node;
        const Inst::Tag op =
            binary_tag(ast_.token(ast_.mainToken(node)).tag);

        InstRef lhs = lower_expr(data.lhs);
        InstRef rhs = lower_expr(data.rhs);
        uint32_t lhs_type = type_of(lhs);
        uint32_t rhs_type = type_of(rhs);

        uint32_t result_type = 0;
        if (op == Inst::Tag::and_ || op == Inst::Tag::or_)
        {
            lhs = coerce_value(lhs, data.lhs, bool_type(), src_loc(node));
            rhs = coerce_value(rhs, data.rhs, bool_type(), src_loc(node));
            result_type = bool_type();
        }
        else if (is_comparison(op))
        {
            if (lhs_type != 0 && rhs_type != 0 && lhs_type != rhs_type)
            {
                rhs = coerce_value(rhs, data.rhs, lhs_type, src_loc(node));
            }
            else if (lhs_type == 0 && rhs_type != 0)
            {
                lhs = coerce_value(lhs, data.lhs, rhs_type, src_loc(node));
            }
            else if (rhs_type == 0 && lhs_type != 0)
            {
                rhs = coerce_value(rhs, data.rhs, lhs_type, src_loc(node));
            }
            result_type = bool_type();
        }
        else if (op == Inst::Tag::shl || op == Inst::Tag::shr)
        {
            result_type = lhs_type != 0 ? lhs_type : rhs_type;
            if (lhs_type != 0 && rhs_type != 0 && lhs_type != rhs_type)
            {
                rhs = coerce_value(rhs, data.rhs, lhs_type, src_loc(node));
            }
            else if (lhs_type == 0 && rhs_type != 0)
            {
                lhs = coerce_value(lhs, data.lhs, rhs_type, src_loc(node));
            }
        }
        else
        {
            result_type = lhs_type != 0 ? lhs_type : rhs_type;
            if (lhs_type != 0 && rhs_type != 0 && lhs_type != rhs_type)
            {
                rhs = coerce_value(rhs, data.rhs, lhs_type, src_loc(node));
            }
            else if (lhs_type == 0 && rhs_type != 0)
            {
                lhs = coerce_value(lhs, data.lhs, rhs_type, src_loc(node));
            }
            else if (rhs_type == 0 && lhs_type != 0)
            {
                rhs = coerce_value(rhs, data.rhs, lhs_type, src_loc(node));
            }
        }

        const InstRef result = builder_.bin_op(op, lhs, rhs, src_loc(node));
        set_type(result, result_type);
        return result;
    }

    InstRef Lowerer::lower_unary(AstNode::NIndex node)
    {
        const TokenTag op = ast_.token(ast_.mainToken(node)).tag;
        const AstNode::NIndex operand = ast_.data(node).lhs;

        if (op == TokenTag::T_BITAND)
        {
            const InstRef place = lower_place(operand);
            const InstRef address =
                builder_.unary_op(Inst::Tag::addr_of, place, src_loc(node));
            set_type(address, pointer_type(type_of(place)));
            return address;
        }
        if (op == TokenTag::T_MUL)
        {
            const InstRef pointer = lower_expr(operand);
            const uint32_t pointer_type_id = type_of(pointer);
            uint32_t pointee = 0;
            if (cir_.type_info(pointer_type_id).kind == TypeKind::Pointer)
            {
                pointee = cir_.type_info(pointer_type_id).element;
            }
            const InstRef place =
                builder_.unary_op(Inst::Tag::deref, pointer, src_loc(node));
            set_type(place, pointee, true);
            const InstRef value = builder_.load(place, src_loc(node));
            set_type(value, pointee);
            return value;
        }
        if (op == TokenTag::T_INC || op == TokenTag::T_DEC)
        {
            const InstRef place = lower_place(operand);
            const uint32_t place_type = type_of(place);
            const InstRef current = builder_.load(place, src_loc(node));
            set_type(current, place_type);
            InstRef one = builder_.int_lit(1, src_loc(node));
            if (place_type != 0)
            {
                one = coerce_value(one, AstNode::NNull, place_type,
                                   src_loc(node));
            }
            const InstRef updated = builder_.bin_op(
                op == TokenTag::T_INC ? Inst::Tag::add : Inst::Tag::sub,
                current, one, src_loc(node));
            set_type(updated, place_type);
            (void)builder_.store(place, updated, src_loc(node));
            return updated;
        }

        if (op == TokenTag::T_MINUS &&
            ast_.tag(operand) == AstNode::Tag::IntLit)
        {
            return lower_literal(operand, true);
        }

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

        const InstRef value = lower_expr(operand);
        const uint32_t operand_type = type_of(value);
        const InstRef result =
            builder_.unary_op(cir_op, value, src_loc(node));
        set_type(result, cir_op == Inst::Tag::not_ ? bool_type()
                                                   : operand_type);
        return result;
    }

    InstRef Lowerer::lower_call(AstNode::NIndex node)
    {
        const auto &call = ast_.data(node).call;

        // Method call: `base.name(args)` where `name` is a struct method.
        if (ast_.tag(call.callee) == AstNode::Tag::FieldAccess)
        {
            const auto &access =
                ast_.data(call.callee).field_access;
            const std::string_view method_name =
                ast_.tokenText(access.field);
            InstRef base_place = try_lower_place(access.base);
            InstRef base_value = InstRef::invalid();
            uint32_t base_type = 0;
            if (base_place.valid())
            {
                base_type = type_of(base_place);
            }
            else
            {
                base_value = lower_expr(access.base);
                base_type = type_of(base_value);
            }

            const StructInfo *info = struct_info_for(base_type);
            if (info != nullptr)
            {
                const auto method = info->methods.find(std::string(method_name));
                if (method != info->methods.end())
                {
                    const uint32_t fn_type = method->second;
                    const TypeInfo &fn = cir_.type_info(fn_type);
                    const InstRef callee =
                        symbol_ref(method_name, fn_type, src_loc(node));

                    std::vector<InstRef> args;
                    args.reserve(call.arg_count + 1);
                    InstRef self =
                        base_place.valid() ? base_place : base_value;
                    if (!fn.params.empty() && fn.params.front() != 0)
                    {
                        self = coerce_value(self, access.base,
                                            fn.params.front(), src_loc(node));
                    }
                    args.push_back(self);
                    for (uint32_t index = 0; index < call.arg_count; ++index)
                    {
                        const AstNode::NIndex arg_node =
                            ast_.extra_data[call.args + index];
                        InstRef arg = lower_expr(arg_node);
                        if (index + 1 < fn.params.size() &&
                            fn.params[index + 1] != 0)
                        {
                            arg = coerce_value(arg, arg_node,
                                               fn.params[index + 1],
                                               src_loc(node));
                        }
                        args.push_back(arg);
                    }

                    const InstRef result =
                        builder_.call(callee, args, src_loc(node));
                    if (fn.result != 0)
                    {
                        set_type(result, fn.result);
                    }
                    return result;
                }
            }
        }

        const InstRef callee = lower_expr(call.callee);
        const uint32_t callee_type = type_of(callee);
        const TypeInfo &fn = cir_.type_info(callee_type);

        std::vector<InstRef> args;
        args.reserve(call.arg_count);
        for (uint32_t index = 0; index < call.arg_count; ++index)
        {
            const AstNode::NIndex arg_node =
                ast_.extra_data[call.args + index];
            InstRef arg = lower_expr(arg_node);
            if (fn.kind == TypeKind::Function && index < fn.params.size() &&
                fn.params[index] != 0)
            {
                arg = coerce_value(arg, arg_node, fn.params[index],
                                   src_loc(node));
            }
            args.push_back(arg);
        }

        const InstRef result = builder_.call(callee, args, src_loc(node));
        if (fn.kind == TypeKind::Function && fn.result != 0)
        {
            set_type(result, fn.result);
        }
        return result;
    }

    InstRef Lowerer::lower_identifier(AstNode::NIndex node)
    {
        const InstRef variable = get_var(node);
        if (variable.valid())
        {
            const InstRef value = builder_.load(variable, src_loc(node));
            set_type(value, type_of(variable));
            return value;
        }

        const std::string_view name = ast_.tokenText(ast_.mainToken(node));
        uint32_t type = 0;
        const auto found = fn_types_.find(std::string(name));
        if (found != fn_types_.end())
        {
            type = found->second;
        }
        return symbol_ref(name, type, src_loc(node));
    }

    InstRef Lowerer::lower_struct_init(AstNode::NIndex node)
    {
        const auto &init = ast_.data(node).struct_init;
        const std::string name = type_name(init.type);
        const auto found = structs_.find(name);

        std::vector<InstRef> elements;
        if (found != structs_.end())
        {
            const StructInfo &info = found->second;
            elements.assign(info.field_types.size(), InstRef::invalid());
            for (uint32_t index = 0; index < init.field_count; ++index)
            {
                const AstNode::TIndex field_token =
                    static_cast<AstNode::TIndex>(
                        ast_.extra_data[init.fields + index * 2]);
                const AstNode::NIndex value_node =
                    ast_.extra_data[init.fields + index * 2 + 1];
                const std::string_view field_name =
                    ast_.tokenText(field_token);
                const auto field = info.field_index.find(std::string(field_name));
                if (field == info.field_index.end())
                {
                    throw LoweringError("unknown struct field in initializer: " +
                                        std::string(field_name));
                }
                InstRef value = lower_expr(value_node);
                value = coerce_value(value, value_node,
                                     info.field_types[field->second],
                                     src_loc(node));
                elements[field->second] = value;
            }
            for (std::size_t index = 0; index < elements.size(); ++index)
            {
                if (!elements[index].valid())
                {
                    throw LoweringError(
                        "struct initializer is missing a field: " +
                        info.field_names[index]);
                }
            }
        }
        else
        {
            elements.reserve(init.field_count);
            for (uint32_t index = 0; index < init.field_count; ++index)
            {
                elements.push_back(
                    lower_expr(ast_.extra_data[init.fields + index * 2 + 1]));
            }
        }

        const InstRef aggregate =
            builder_.aggregate_init(elements, src_loc(node));
        if (found != structs_.end())
        {
            set_type(aggregate, found->second.type_id);
        }
        return aggregate;
    }

    InstRef Lowerer::lower_array_init(AstNode::NIndex node)
    {
        const auto &data = ast_.data(node).extra_data;
        std::vector<InstRef> elements;
        elements.reserve(data.count);
        uint32_t element_type = 0;
        for (uint32_t index = 0; index < data.count; ++index)
        {
            InstRef element = lower_expr(ast_.extra_data[data.at + index]);
            if (element_type == 0)
            {
                element_type = type_of(element);
            }
            elements.push_back(element);
        }

        uint32_t array_type = 0;
        if (element_type != 0)
        {
            for (std::size_t index = 0; index < elements.size(); ++index)
            {
                elements[index] = coerce_value(
                    elements[index], AstNode::NNull, element_type,
                    src_loc(node));
            }
            TypeInfo info;
            info.kind = TypeKind::Array;
            info.element = element_type;
            info.length = elements.size();
            info.display = "[" +
                           std::string(cir_.type_display(element_type)) +
                           "; " + std::to_string(elements.size()) + "]";
            array_type = cir_.intern_type(info);
        }

        const InstRef aggregate =
            builder_.aggregate_init(elements, src_loc(node));
        set_type(aggregate, array_type);
        return aggregate;
    }

    InstRef Lowerer::lower_place(AstNode::NIndex node)
    {
        const InstRef place = try_lower_place(node);
        if (!place.valid())
        {
            throw LoweringError(
                "CIR assignment target is not a supported place");
        }
        return place;
    }

    InstRef Lowerer::try_lower_place(AstNode::NIndex node)
    {
        if (node == AstNode::NNull)
        {
            return InstRef::invalid();
        }
        switch (ast_.tag(node))
        {
        case AstNode::Tag::Identifier:
            return get_var(node);
        case AstNode::Tag::Paren:
            return try_lower_place(ast_.data(node).lhs);
        case AstNode::Tag::Unary:
        {
            if (ast_.token(ast_.mainToken(node)).tag != TokenTag::T_MUL)
            {
                return InstRef::invalid();
            }
            const InstRef pointer = lower_expr(ast_.data(node).lhs);
            const uint32_t pointer_type_id = type_of(pointer);
            uint32_t pointee = 0;
            if (cir_.type_info(pointer_type_id).kind == TypeKind::Pointer)
            {
                pointee = cir_.type_info(pointer_type_id).element;
            }
            const InstRef place = builder_.unary_op(
                Inst::Tag::deref, pointer, src_loc(node));
            set_type(place, pointee, true);
            return place;
        }
        case AstNode::Tag::FieldAccess:
            return lower_field_place(node);
        case AstNode::Tag::IndexExpr:
            return lower_index_place(node);
        default:
            return InstRef::invalid();
        }
    }

    InstRef Lowerer::lower_field_place(AstNode::NIndex node)
    {
        const auto &access = ast_.data(node).field_access;
        const std::string_view field_name = ast_.tokenText(access.field);

        InstRef base_place = try_lower_place(access.base);
        InstRef base_value = InstRef::invalid();
        uint32_t base_type = 0;
        if (base_place.valid())
        {
            base_type = type_of(base_place);
        }
        else
        {
            base_value = lower_expr(access.base);
            base_type = type_of(base_value);
        }

        // Auto-dereference one pointer layer.
        const TypeInfo &base_info = cir_.type_info(base_type);
        if (base_info.kind == TypeKind::Pointer)
        {
            InstRef pointer = base_place.valid()
                                  ? builder_.load(base_place, src_loc(node))
                                  : base_value;
            set_type(pointer, base_type);
            const InstRef dereferenced = builder_.unary_op(
                Inst::Tag::deref, pointer, src_loc(node));
            set_type(dereferenced, base_info.element, true);
            base_place = dereferenced;
            base_type = base_info.element;
        }

        if (!base_place.valid())
        {
            base_place =
                materialize_place(base_value, access.base, base_type);
        }

        uint32_t field_index = 0;
        uint32_t field_type = 0;
        const StructInfo *info = struct_info_for(base_type);
        if (info != nullptr)
        {
            const auto field = info->field_index.find(std::string(field_name));
            if (field == info->field_index.end())
            {
                throw LoweringError("unknown struct field: " +
                                    std::string(field_name));
            }
            field_index = field->second;
            field_type = info->field_types[field_index];
        }

        const InstRef place =
            builder_.field_access(base_place, field_index, src_loc(node));
        set_type(place, field_type, true);
        return place;
    }

    InstRef Lowerer::lower_index_place(AstNode::NIndex node)
    {
        const auto &data = ast_.data(node).node_and_node;
        InstRef base_place = try_lower_place(data.lhs);
        uint32_t base_type = 0;
        if (base_place.valid())
        {
            base_type = type_of(base_place);
        }
        else
        {
            const InstRef base_value = lower_expr(data.lhs);
            base_type = type_of(base_value);
            base_place =
                materialize_place(base_value, data.lhs, base_type);
        }

        uint32_t element_type = 0;
        const TypeInfo &base_info = cir_.type_info(base_type);
        if (base_info.kind == TypeKind::Array ||
            base_info.kind == TypeKind::Slice ||
            base_info.kind == TypeKind::Pointer)
        {
            element_type = base_info.element;
        }

        InstRef index = lower_expr(data.rhs);
        index = coerce_value(index, data.rhs, usize_type(), src_loc(node));

        const InstRef place =
            builder_.index(base_place, index, src_loc(node));
        set_type(place, element_type, true);
        return place;
    }

    // =======================================================================
    // Typing helpers
    // =======================================================================
    uint32_t Lowerer::type_of(InstRef ref) const
    {
        return cir_.value_info_of(ref).type;
    }

    bool Lowerer::is_place(InstRef ref) const
    {
        return cir_.value_info_of(ref).is_place;
    }

    void Lowerer::set_type(InstRef ref, uint32_t type, bool place)
    {
        if (!ref.valid())
        {
            return;
        }
        cir_.set_value_info(ref, ValueInfo{type, place});
    }

    void Lowerer::set_literal_type(InstRef ref, AstNode::NIndex node,
                                   uint32_t target)
    {
        if (node == AstNode::NNull || target == 0)
        {
            return;
        }
        const TypeInfo &info = cir_.type_info(target);
        bool compatible = false;
        switch (ast_.tag(node))
        {
        case AstNode::Tag::IntLit:
            compatible = info.kind == TypeKind::Int ||
                         info.kind == TypeKind::UInt ||
                         info.kind == TypeKind::Float ||
                         info.kind == TypeKind::Char;
            break;
        case AstNode::Tag::FloatLit:
            compatible = info.kind == TypeKind::Float;
            break;
        case AstNode::Tag::CharLit:
            compatible = info.kind == TypeKind::Char ||
                         info.kind == TypeKind::Int ||
                         info.kind == TypeKind::UInt;
            break;
        case AstNode::Tag::BoolLit:
            compatible = info.kind == TypeKind::Bool;
            break;
        case AstNode::Tag::NullLit:
            compatible = info.kind == TypeKind::Pointer ||
                         info.kind == TypeKind::String ||
                         info.kind == TypeKind::Null;
            break;
        default:
            break;
        }
        if (compatible)
        {
            cir_.set_value_info(ref, ValueInfo{target, false});
        }
    }

    InstRef Lowerer::coerce_value(InstRef value, AstNode::NIndex value_node,
                                  uint32_t target, LazySrcLoc src)
    {
        if (!value.valid() || target == 0)
        {
            return value;
        }
        uint32_t current = type_of(value);
        if (current == target)
        {
            return value;
        }
        const TypeInfo &to = cir_.type_info(target);
        if (current == 0)
        {
            if (value_node != AstNode::NNull &&
                is_literal_node(ast_.tag(value_node)))
            {
                set_literal_type(value, value_node, target);
            }
            return value;
        }

        const TypeInfo &from = cir_.type_info(current);
        if (is_literal_node(ast_.tag(value_node)))
        {
            set_literal_type(value, value_node, target);
            if (type_of(value) == target)
            {
                return value;
            }
        }

        // A place is converted to its value unless a pointer is requested.
        if (is_place(value) && to.kind != TypeKind::Pointer)
        {
            value = builder_.load(value, src);
            set_type(value, current);
            current = type_of(value);
            if (current == target)
            {
                return value;
            }
        }
        // Taking the address of a place when a pointer is requested.
        if (is_place(value) && to.kind == TypeKind::Pointer &&
            from.kind != TypeKind::Pointer)
        {
            const InstRef address =
                builder_.unary_op(Inst::Tag::addr_of, value, src);
            const uint32_t pointer = pointer_type(current);
            set_type(address, pointer);
            value = address;
            current = pointer;
            if (current == target)
            {
                return value;
            }
        }
        if (current == target)
        {
            return value;
        }

        const TypeInfo &now = cir_.type_info(current);
        const bool numeric_cast = is_numeric_kind(now.kind) &&
                                  is_numeric_kind(to.kind);
        const bool pointer_cast = now.kind == TypeKind::Pointer &&
                                  to.kind == TypeKind::Pointer;
        if (numeric_cast || pointer_cast)
        {
            const InstRef casted = builder_.cast(value, target, src);
            set_type(casted, target);
            return casted;
        }
        return value;
    }

    InstRef Lowerer::coerce_condition(InstRef value, AstNode::NIndex node)
    {
        const uint32_t type = type_of(value);
        if (type == 0 || cir_.type_info(type).kind == TypeKind::Bool)
        {
            return value;
        }
        const InstRef casted =
            builder_.cast(value, bool_type(), src_loc(node));
        set_type(casted, bool_type());
        return casted;
    }

    InstRef Lowerer::materialize_place(InstRef value, AstNode::NIndex node,
                                       uint32_t type)
    {
        const std::string spelling =
            type == 0 ? std::string("unknown")
                      : std::string(cir_.type_display(type));
        const InstRef place =
            builder_.alloca_slot("$tmp", spelling, src_loc(node));
        set_type(place, type, true);
        (void)builder_.store(place, value, src_loc(node));
        return place;
    }

    uint32_t Lowerer::bool_type()
    {
        return cir_.intern_type("bool");
    }

    uint32_t Lowerer::usize_type()
    {
        return cir_.intern_type("usize");
    }

    uint32_t Lowerer::void_type()
    {
        return cir_.intern_type("void");
    }

    uint32_t Lowerer::pointer_type(uint32_t pointee)
    {
        TypeInfo info;
        info.kind = TypeKind::Pointer;
        info.element = pointee;
        info.display = "*" + std::string(
                                pointee == 0 ? "unknown"
                                             : cir_.type_display(pointee));
        return cir_.intern_type(info);
    }

    const Lowerer::StructInfo *Lowerer::struct_info_for(uint32_t type) const
    {
        if (type == 0)
        {
            return nullptr;
        }
        const TypeInfo &info = cir_.type_info(type);
        if (info.kind == TypeKind::Pointer)
        {
            return struct_info_for(info.element);
        }
        if (info.kind != TypeKind::Struct)
        {
            return nullptr;
        }
        const auto found = structs_.find(std::string(info.display));
        return found == structs_.end() ? nullptr : &found->second;
    }

    uint32_t Lowerer::resolve_type(AstNode::NIndex type_node)
    {
        if (type_node == AstNode::NNull)
        {
            return 0;
        }
        switch (ast_.tag(type_node))
        {
        case AstNode::Tag::TypeName:
        case AstNode::Tag::Identifier:
        {
            const std::string_view name =
                ast_.tokenText(ast_.mainToken(type_node));
            if (name.empty())
            {
                return 0;
            }
            const auto found = structs_.find(std::string(name));
            if (found != structs_.end())
            {
                return found->second.type_id;
            }
            return cir_.intern_type(name);
        }
        case AstNode::Tag::TypePointer:
        {
            const uint32_t pointee =
                resolve_type(ast_.data(type_node).lhs);
            return pointer_type(pointee);
        }
        case AstNode::Tag::TypeArray:
        {
            const auto &data = ast_.data(type_node).node_and_node;
            const uint32_t element = resolve_type(data.lhs);
            uint64_t length = 0;
            if (data.rhs != AstNode::NNull)
            {
                const std::string_view text =
                    ast_.tokenText(ast_.mainToken(data.rhs));
                const auto literal = support::parse_integer_literal(text);
                if (literal)
                {
                    length = literal->value;
                }
            }
            TypeInfo info;
            info.kind = TypeKind::Array;
            info.element = element;
            info.length = length;
            info.display = "[" +
                           std::string(element == 0
                                           ? "unknown"
                                           : cir_.type_display(element)) +
                           "; " + std::to_string(length) + "]";
            return cir_.intern_type(info);
        }
        case AstNode::Tag::TypeFn:
        {
            TypeInfo info;
            info.kind = TypeKind::Function;
            const ast::IndexList params = ast_.parameters(type_node);
            info.params.reserve(params.size());
            for (const AstNode::NIndex param : params)
            {
                info.params.push_back(resolve_type(param));
            }
            info.result = resolve_type(ast_.returnType(type_node));
            if (info.result == 0)
            {
                info.result = void_type();
            }
            return cir_.intern_type(info);
        }
        case AstNode::Tag::Paren:
            return resolve_type(ast_.data(type_node).lhs);
        default:
            return cir_.intern_type(type_name(type_node));
        }
    }

    std::string Lowerer::type_name(AstNode::NIndex type_node) const
    {
        if (type_node == AstNode::NNull)
        {
            return {};
        }
        switch (ast_.tag(type_node))
        {
        case AstNode::Tag::TypeName:
        case AstNode::Tag::Identifier:
            return std::string(ast_.tokenText(ast_.mainToken(type_node)));
        case AstNode::Tag::TypePointer:
            return "*" + type_name(ast_.data(type_node).lhs);
        case AstNode::Tag::TypeArray:
        {
            const auto &data = ast_.data(type_node).node_and_node;
            const std::string element = type_name(data.lhs);
            if (data.rhs == AstNode::NNull)
            {
                return "[]" + element;
            }
            return "[" + element + "; " +
                   std::string(ast_.tokenText(ast_.mainToken(data.rhs))) +
                   "]";
        }
        case AstNode::Tag::TypeFn:
        {
            std::string spelling = "fn(";
            const ast::IndexList params = ast_.parameters(type_node);
            for (std::size_t index = 0; index < params.size(); ++index)
            {
                if (index != 0)
                {
                    spelling += ", ";
                }
                spelling += type_name(params[index]);
            }
            spelling += ")";
            const AstNode::NIndex result = ast_.returnType(type_node);
            if (result != AstNode::NNull)
            {
                spelling += " -> " + type_name(result);
            }
            return spelling;
        }
        case AstNode::Tag::Paren:
            return type_name(ast_.data(type_node).lhs);
        default:
            return std::string(ast_.tokenText(ast_.mainToken(type_node)));
        }
    }

    InstRef Lowerer::make_block(std::vector<InstRef> body,
                                AstNode::NIndex node,
                                TerminatorKind terminator)
    {
        const LazySrcLoc src =
            node == AstNode::NNull ? LazySrcLoc::unneeded() : src_loc(node);
        const InstRef block = builder_.block(body, src);

        BlockInfo info;
        info.terminator = terminator;
        for (const InstRef child : body)
        {
            switch (cir_.tag(child))
            {
            case Inst::Tag::condbr:
            {
                info.terminator = TerminatorKind::CondBranch;
                const uint32_t start =
                    static_cast<uint32_t>(cir_.data_of(child));
                if (start + 2 < cir_.extra.size())
                {
                    info.successors = {cir_.extra[start + 1],
                                       cir_.extra[start + 2]};
                }
                break;
            }
            case Inst::Tag::br:
            {
                info.terminator = TerminatorKind::Branch;
                const uint32_t target =
                    static_cast<uint32_t>(cir_.data_of(child));
                if (target != UINT32_MAX)
                {
                    info.successors = {target};
                }
                break;
            }
            case Inst::Tag::ret:
                info.terminator = TerminatorKind::Return;
                break;
            default:
                break;
            }
        }
        cir_.set_block_info(block, std::move(info));
        return block;
    }

    LazySrcLoc Lowerer::src_loc(AstNode::NIndex node) const
    {
        if (node == AstNode::NNull)
        {
            return LazySrcLoc::unneeded();
        }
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

    InstRef Lowerer::symbol_ref(std::string_view name, uint32_t type,
                                LazySrcLoc src)
    {
        const uint32_t symbol_id =
            pool_ == nullptr ? 0 : pool_->intern_symbol(name);
        const InstRef ref = symbol_id == 0
                                ? builder_.symbol(name, src)
                                : builder_.symbol_ref(name, symbol_id, src);
        set_type(ref, type);
        return ref;
    }

} // namespace cora::cir
