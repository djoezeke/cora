/**
 * @file Lowering.cpp
 * @brief Implements AST-to-CIR lowering for the surface language.
 *
 * The lowerer walks the compact AST once and emits CIR instructions in
 * source order. Declarations and expressions map directly to their CIR
 * counterparts; structured statements become reachable CIR blocks so the
 * verifier can walk the resulting control-flow graph. The representation is
 * intentionally untyped at this stage: later phases may attach typed value
 * metadata without changing the emitted instruction shape.
 */

#include <Cora/CIR/Builder.h>
#include <Cora/CIR/Lowering.h>
#include <Cora/Parser/Parser.h>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace cora::cir
{
    namespace
    {
        using ast::Node;

        /**
         * @brief Returns true when `index` names a real AST node.
         *
         * @param[in] ast Owning syntax tree.
         * @param[in] index Candidate node index.
         * @return True when the index is within the node table.
         */
        [[nodiscard]] bool is_node(const ast::AST &ast,
                                   Node::NIndex index) noexcept
        {
            return index != Node::NNull && index < ast.nodeCount();
        }

        /**
         * @brief Returns true when `index` names a node with `tag`.
         *
         * @param[in] ast Owning syntax tree.
         * @param[in] index Candidate node index.
         * @param[in] tag Expected node tag.
         * @return True when the node exists and has the requested tag.
         */
        [[nodiscard]] bool is_tag(const ast::AST &ast, Node::NIndex index,
                                  Node::Tag tag) noexcept
        {
            return is_node(ast, index) && ast.tag(index) == tag;
        }

        /**
         * @brief Maps an expression operator token to a CIR opcode.
         *
         * @param[in] tag Binary operator token.
         * @return Matching CIR opcode, or `Inst::Tag::invalid`.
         */
        [[nodiscard]] Inst::Tag binary_opcode(Token::Tag tag) noexcept
        {
            switch (tag)
            {
            case Token::Tag::T_PLUS:
                return Inst::Tag::add;
            case Token::Tag::T_MINUS:
                return Inst::Tag::sub;
            case Token::Tag::T_MUL:
                return Inst::Tag::mul;
            case Token::Tag::T_DIV:
                return Inst::Tag::div;
            case Token::Tag::T_MOD:
                return Inst::Tag::mod;
            case Token::Tag::T_BITAND:
                return Inst::Tag::bit_and;
            case Token::Tag::T_BITOR:
                return Inst::Tag::bit_or;
            case Token::Tag::T_XOR:
                return Inst::Tag::bit_xor;
            case Token::Tag::T_SHL:
                return Inst::Tag::shl;
            case Token::Tag::T_SHR:
                return Inst::Tag::shr;
            case Token::Tag::T_EQ:
                return Inst::Tag::eq;
            case Token::Tag::T_NEQ:
                return Inst::Tag::neq;
            case Token::Tag::T_LT:
                return Inst::Tag::lt;
            case Token::Tag::T_LTEQ:
                return Inst::Tag::lte;
            case Token::Tag::T_GT:
                return Inst::Tag::gt;
            case Token::Tag::T_GTEQ:
                return Inst::Tag::gte;
            case Token::Tag::T_ANDAND:
                return Inst::Tag::and_;
            case Token::Tag::T_OROR:
                return Inst::Tag::or_;
            default:
                return Inst::Tag::invalid;
            }
        }

        /**
         * @brief Maps a compound assignment token to its binary opcode.
         *
         * @param[in] tag Assignment operator token.
         * @return Matching arithmetic opcode, or `Inst::Tag::invalid`.
         */
        [[nodiscard]] Inst::Tag compound_opcode(Token::Tag tag) noexcept
        {
            switch (tag)
            {
            case Token::Tag::T_PLUSEQ:
                return Inst::Tag::add;
            case Token::Tag::T_MINUSEQ:
                return Inst::Tag::sub;
            case Token::Tag::T_MULEQ:
                return Inst::Tag::mul;
            case Token::Tag::T_DIVEQ:
                return Inst::Tag::div;
            case Token::Tag::T_MODEQ:
                return Inst::Tag::mod;
            case Token::Tag::T_ANDEQ:
                return Inst::Tag::bit_and;
            case Token::Tag::T_OREQ:
                return Inst::Tag::bit_or;
            case Token::Tag::T_XOREQ:
                return Inst::Tag::bit_xor;
            case Token::Tag::T_SHLEQ:
                return Inst::Tag::shl;
            case Token::Tag::T_SHREQ:
                return Inst::Tag::shr;
            default:
                return Inst::Tag::invalid;
            }
        }

        /**
         * @brief Lowers one syntax tree into an existing CIR container.
         */
        class LoweringContext final
        {
        public:
            /**
             * @brief Creates a lowering context bound to `ast` and `cir`.
             *
             * @param[in] ast Source tree; must outlive the context.
             * @param[in,out] cir Destination representation.
             */
            LoweringContext(const ast::AST &ast, CIR &cir)
                : ast_(ast), cir_(cir), builder_(cir)
            {
                scopes_.emplace_back();
            }

            /// @brief Lowers every top-level declaration reachable from the root.
            void lower()
            {
                if (!is_tag(ast_, ast_.root, Node::Tag::Root))
                {
                    return;
                }

                const Node::Data &root = ast_.data(ast_.root);
                const ast::IndexList declarations =
                    ast_.extra(root.extra_data.at, root.extra_data.count);
                for (const Node::NIndex declaration : declarations)
                {
                    lower_top_level(declaration);
                }
            }

        private:
            /**
             * @brief A named local storage slot.
             */
            struct Binding
            {
                InstRef place = InstRef::invalid(); ///< Slot or parameter value.
                bool is_place = true;               ///< True for addressable slots.
            };

            /**
             * @brief Active `break`/`continue` targets for one loop.
             */
            struct LoopTargets
            {
                InstRef break_block = InstRef::invalid();    ///< Loop exit.
                InstRef continue_block = InstRef::invalid(); ///< Loop header.
            };

            using Scope = std::unordered_map<std::string, Binding>;

            /**
             * @brief Lowers one top-level declaration.
             *
             * @param[in] declaration Declaration root node.
             */
            void lower_top_level(Node::NIndex declaration)
            {
                if (!is_node(ast_, declaration))
                {
                    return;
                }

                switch (ast_.tag(declaration))
                {
                case Node::Tag::FnDecl:
                    lower_function(declaration);
                    break;
                case Node::Tag::StructDecl:
                    lower_struct(declaration);
                    break;
                case Node::Tag::LetDecl:
                case Node::Tag::ConstDecl:
                {
                    std::vector<InstRef> instructions;
                    lower_declaration(declaration, instructions);
                    break;
                }
                default:
                    break;
                }
            }

            /**
             * @brief Lowers a function signature and body.
             *
             * @param[in] declaration Function declaration node.
             */
            void lower_function(Node::NIndex declaration)
            {
                push_scope();

                std::vector<InstRef> parameters;
                const ast::IndexList params = ast_.parameters(declaration);
                for (const Node::NIndex param : params)
                {
                    if (!is_node(ast_, param))
                    {
                        continue;
                    }

                    std::string name = node_text(param);
                    if (name.empty())
                    {
                        name = "arg" + std::to_string(parameters.size());
                    }
                    std::string type = type_text(ast_.paramType(param));
                    if (type.empty())
                    {
                        type = "unknown";
                    }

                    const InstRef binding = builder_.param(name, type);
                    parameters.push_back(binding);
                    bind(std::move(name), binding, false);
                }

                const Node::NIndex body_node = ast_.data(declaration).fn_decl.body;
                const InstRef body = lower_function_body(body_node);

                std::string name = node_text(declaration);
                if (name.empty())
                {
                    name = "<anonymous>";
                }
                std::string return_type = type_text(ast_.returnType(declaration));

                (void)builder_.function(name, return_type, parameters, body);
                pop_scope();
            }

            /**
             * @brief Lowers a function body or an empty declaration.
             *
             * @param[in] body Body node, or `NNull`.
             * @return Body block reference.
             */
            InstRef lower_function_body(Node::NIndex body)
            {
                std::vector<InstRef> instructions;
                push_scope();
                if (is_tag(ast_, body, Node::Tag::Block))
                {
                    for (const Node::NIndex statement : block_statements(body))
                    {
                        lower_statement(statement, instructions);
                    }
                }
                else if (is_node(ast_, body))
                {
                    lower_statement(body, instructions);
                }
                pop_scope();
                return builder_.block(instructions);
            }

            /**
             * @brief Lowers a struct declaration to a `struct_type` instruction.
             *
             * @param[in] declaration Struct declaration node.
             */
            void lower_struct(Node::NIndex declaration)
            {
                const Node::Data &data = ast_.data(declaration);
                const ast::IndexList fields =
                    ast_.extra(data.extra_data.at, data.extra_data.count);

                std::vector<std::string> names;
                std::vector<std::string> types;
                names.reserve(fields.size());
                types.reserve(fields.size());
                for (const Node::NIndex field : fields)
                {
                    if (is_tag(ast_, field, Node::Tag::FieldDecl))
                    {
                        names.push_back(node_text(field));
                        types.push_back(
                            type_text(ast_.data(field).let_decl.type));
                    }
                }

                std::vector<StructFieldDef> definitions;
                definitions.reserve(names.size());
                for (std::size_t index = 0; index < names.size(); ++index)
                {
                    definitions.push_back(
                        StructFieldDef{names[index], types[index]});
                }

                std::string name = node_text(declaration);
                if (name.empty())
                {
                    name = "<anonymous>";
                }
                (void)builder_.struct_type(name, definitions);
            }

            /**
             * @brief Lowers a local or top-level binding declaration.
             *
             * @param[in] declaration `LetDecl` or `ConstDecl` node.
             * @param[in,out] out Instruction list receiving the declaration.
             */
            void lower_declaration(Node::NIndex declaration,
                                   std::vector<InstRef> &out)
            {
                std::string name = node_text(declaration);
                if (name.empty())
                {
                    name = "<anonymous>";
                }

                std::string type =
                    type_text(ast_.data(declaration).let_decl.type);
                if (type.empty())
                {
                    type = "unknown";
                }

                const InstRef place = builder_.alloca_slot(name, type);
                out.push_back(place);
                bind(std::move(name), place);

                const Node::NIndex init =
                    ast_.data(declaration).let_decl.init;
                if (is_node(ast_, init))
                {
                    const InstRef value = lower_expr_into(init, out);
                    out.push_back(builder_.store(place, value));
                }
            }

            /**
             * @brief Lowers one statement into the current instruction list.
             *
             * @param[in] statement Statement node.
             * @param[in,out] out Instructions for the current block.
             */
            void lower_statement(Node::NIndex statement,
                                 std::vector<InstRef> &out)
            {
                if (!is_node(ast_, statement))
                {
                    return;
                }

                const Node::Data &data = ast_.data(statement);
                switch (ast_.tag(statement))
                {
                case Node::Tag::Block:
                    push_scope();
                    for (const Node::NIndex child : block_statements(statement))
                    {
                        lower_statement(child, out);
                    }
                    pop_scope();
                    break;

                case Node::Tag::LetDecl:
                case Node::Tag::ConstDecl:
                    lower_declaration(statement, out);
                    break;

                case Node::Tag::ExprStmt:
                    (void)lower_expr_into(data.lhs, out);
                    break;

                case Node::Tag::Return:
                {
                    const InstRef value = is_node(ast_, data.lhs)
                                              ? lower_expr_into(data.lhs, out)
                                              : InstRef::invalid();
                    out.push_back(builder_.ret(value));
                    break;
                }

                case Node::Tag::IfSimple:
                case Node::Tag::IfFull:
                    lower_if(statement, out);
                    break;

                case Node::Tag::While:
                    lower_while(statement, out);
                    break;

                case Node::Tag::ForC:
                    lower_for(statement, out);
                    break;

                case Node::Tag::ForRange:
                    lower_for_range(statement, out);
                    break;

                case Node::Tag::Break:
                    if (!loops_.empty())
                    {
                        out.push_back(
                            builder_.br(loops_.back().break_block));
                    }
                    break;

                case Node::Tag::Continue:
                    if (!loops_.empty())
                    {
                        out.push_back(
                            builder_.br(loops_.back().continue_block));
                    }
                    break;

                case Node::Tag::Defer:
                    lower_statement(data.lhs, out);
                    break;

                default:
                    (void)lower_expr_into(statement, out);
                    break;
                }
            }

            /**
             * @brief Lowers an `if` or `if`/`else` statement.
             *
             * @param[in] statement Conditional node.
             * @param[in,out] out Instructions for the current block.
             */
            void lower_if(Node::NIndex statement, std::vector<InstRef> &out)
            {
                const Node::Data &data = ast_.data(statement);
                InstRef cond = InstRef::invalid();
                Node::NIndex then_body = Node::NNull;
                Node::NIndex else_body = Node::NNull;
                if (ast_.tag(statement) == Node::Tag::IfSimple)
                {
                    cond = lower_expr_into(data.cond_then.cond, out);
                    then_body = data.cond_then.then_body;
                }
                else
                {
                    cond = lower_expr_into(data.cond_then_else.cond, out);
                    then_body = data.cond_then_else.then_body;
                    else_body = data.cond_then_else.else_body;
                }

                const InstRef then_block = build_block(body_statements(then_body));
                const InstRef else_block =
                    is_node(ast_, else_body)
                        ? build_block(body_statements(else_body))
                        : builder_.block({});
                out.push_back(builder_.condbr(cond, then_block, else_block));
            }

            /**
             * @brief Lowers a `while` loop.
             *
             * @param[in] statement Loop node.
             * @param[in,out] out Instructions for the current block.
             */
            void lower_while(Node::NIndex statement, std::vector<InstRef> &out)
            {
                const Node::Data &data = ast_.data(statement);

                std::vector<InstRef> header_instructions;
                const InstRef cond =
                    lower_expr_into(data.cond_then.cond, header_instructions);

                const InstRef header = builder_.placeholder();
                const InstRef after = builder_.placeholder();
                loops_.push_back(LoopTargets{after, header});

                std::vector<InstRef> body_instructions;
                push_scope();
                for (const Node::NIndex child :
                     body_statements(data.cond_then.then_body))
                {
                    lower_statement(child, body_instructions);
                }
                pop_scope();
                body_instructions.push_back(builder_.br(header));
                const InstRef body = builder_.block(body_instructions);
                loops_.pop_back();

                header_instructions.push_back(
                    builder_.condbr(cond, body, after));
                patch_block(header, header_instructions, Inst::Tag::loop);
                patch_block(after, {});
                out.push_back(builder_.br(header));
            }

            /**
             * @brief Lowers a C-style `for` loop.
             *
             * @param[in] statement Loop node.
             * @param[in,out] out Instructions for the current block.
             */
            void lower_for(Node::NIndex statement, std::vector<InstRef> &out)
            {
                const Node::Data &data = ast_.data(statement);
                const ast::IndexList parts =
                    ast_.extra(data.for_c.parts, data.for_c.part_count);
                const Node::NIndex init = parts.size() > 0 ? parts[0] : Node::NNull;
                const Node::NIndex condition =
                    parts.size() > 1 ? parts[1] : Node::NNull;
                const Node::NIndex step = parts.size() > 2 ? parts[2] : Node::NNull;

                if (is_node(ast_, init))
                {
                    if (is_tag(ast_, init, Node::Tag::LetDecl) ||
                        is_tag(ast_, init, Node::Tag::ConstDecl))
                    {
                        lower_declaration(init, out);
                    }
                    else
                    {
                        (void)lower_expr_into(init, out);
                    }
                }

                std::vector<InstRef> header_instructions;
                InstRef cond = InstRef::invalid();
                if (is_node(ast_, condition))
                {
                    cond = lower_expr_into(condition, header_instructions);
                }
                else
                {
                    cond = builder_.bool_lit(true);
                    header_instructions.push_back(cond);
                }

                const InstRef header = builder_.placeholder();
                const InstRef after = builder_.placeholder();
                loops_.push_back(LoopTargets{after, header});

                std::vector<InstRef> body_instructions;
                push_scope();
                for (const Node::NIndex child :
                     body_statements(data.for_c.body))
                {
                    lower_statement(child, body_instructions);
                }
                if (is_node(ast_, step))
                {
                    (void)lower_expr_into(step, body_instructions);
                }
                pop_scope();
                body_instructions.push_back(builder_.br(header));
                const InstRef body = builder_.block(body_instructions);
                loops_.pop_back();

                header_instructions.push_back(
                    builder_.condbr(cond, body, after));
                patch_block(header, header_instructions, Inst::Tag::loop);
                patch_block(after, {});
                out.push_back(builder_.br(header));
            }

            /**
             * @brief Lowers a range-based `for` loop.
             *
             * @param[in] statement Loop node.
             * @param[in,out] out Instructions for the current block.
             */
            void lower_for_range(Node::NIndex statement,
                                 std::vector<InstRef> &out)
            {
                const Node::Data &data = ast_.data(statement);
                if (is_node(ast_, data.for_range.iterable))
                {
                    (void)lower_expr_into(data.for_range.iterable, out);
                }

                push_scope();
                if (is_tag(ast_, data.for_range.binding, Node::Tag::LetDecl))
                {
                    const Node::NIndex binding = data.for_range.binding;
                    std::string name = node_text(binding);
                    if (name.empty())
                    {
                        name = "<item>";
                    }
                    const InstRef place = builder_.alloca_slot(name, "unknown");
                    out.push_back(place);
                    bind(std::move(name), place);
                }

                std::vector<InstRef> header_instructions;
                const InstRef cond = builder_.bool_lit(true);
                header_instructions.push_back(cond);

                const InstRef header = builder_.placeholder();
                const InstRef after = builder_.placeholder();
                loops_.push_back(LoopTargets{after, header});

                std::vector<InstRef> body_instructions;
                for (const Node::NIndex child :
                     body_statements(data.for_range.body))
                {
                    lower_statement(child, body_instructions);
                }
                body_instructions.push_back(builder_.br(header));
                const InstRef body = builder_.block(body_instructions);
                loops_.pop_back();

                header_instructions.push_back(
                    builder_.condbr(cond, body, after));
                patch_block(header, header_instructions, Inst::Tag::loop);
                patch_block(after, {});
                out.push_back(builder_.br(header));
                pop_scope();
            }

            /**
             * @brief Builds a block from a statement list.
             *
             * @param[in] statements Statements in source order.
             * @return Newly emitted block reference.
             */
            InstRef build_block(const std::vector<Node::NIndex> &statements)
            {
                std::vector<InstRef> instructions;
                push_scope();
                for (const Node::NIndex statement : statements)
                {
                    lower_statement(statement, instructions);
                }
                pop_scope();
                return builder_.block(instructions);
            }

            /**
             * @brief Patches a placeholder into a block or loop.
             *
             * @param[in] block Placeholder instruction.
             * @param[in] body Instructions contained in the block.
             * @param[in] tag Block kind; defaults to `block`.
             * @return `block`, for chaining.
             */
            InstRef patch_block(InstRef block, const std::vector<InstRef> &body,
                                Inst::Tag tag = Inst::Tag::block)
            {
                const std::uint32_t start =
                    static_cast<std::uint32_t>(cir_.extra.size());
                for (const InstRef instruction : body)
                {
                    cir_.extra.push_back(instruction.index);
                }
                const std::uint64_t data =
                    (static_cast<std::uint64_t>(body.size()) << 32) | start;
                return builder_.patch(block, tag, data);
            }

            /**
             * @brief Lowers an expression and records every emitted
             *        instruction in `out`.
             *
             * CIR blocks store explicit instruction membership, while the
             * builder appends instructions to the flat stream. This helper
             * captures the instructions produced while lowering one
             * expression so side effects such as `store` and operand loads
             * become reachable members of the owning block.
             *
             * @param[in] expression Expression node.
             * @param[in,out] out Instruction list receiving emitted members.
             * @return Emitted value reference.
             */
            InstRef lower_expr_into(Node::NIndex expression,
                                    std::vector<InstRef> &out)
            {
                const std::size_t start = cir_.size();
                const InstRef value = lower_expr(expression);
                for (std::size_t index = start; index < cir_.size(); ++index)
                {
                    out.push_back(
                        InstRef::make(static_cast<std::uint32_t>(index)));
                }
                return value;
            }

            /**
             * @brief Lowers an expression to a value reference.
             *
             * @param[in] expression Expression node.
             * @return Emitted value reference.
             */
            InstRef lower_expr(Node::NIndex expression)
            {
                if (!is_node(ast_, expression))
                {
                    return builder_.int_lit(0);
                }

                const Node::Data &data = ast_.data(expression);
                switch (ast_.tag(expression))
                {
                case Node::Tag::Identifier:
                {
                    const std::string name = node_text(expression);
                    if (const auto binding = lookup(name); binding.has_value())
                    {
                        return binding->is_place
                                   ? builder_.load(binding->place)
                                   : binding->place;
                    }
                    return builder_.symbol(name);
                }

                case Node::Tag::IntLit:
                    return lower_int_literal(expression);
                case Node::Tag::FloatLit:
                    return lower_float_literal(expression);
                case Node::Tag::StringLit:
                    return lower_string_literal(expression);
                case Node::Tag::CharLit:
                    return lower_char_literal(expression);
                case Node::Tag::BoolLit:
                    return builder_.bool_lit(
                        ast_.tokenText(ast_.mainToken(expression)) == "true");
                case Node::Tag::NullLit:
                    return builder_.null_lit();

                case Node::Tag::Paren:
                    return lower_expr(data.lhs);

                case Node::Tag::Unary:
                    return lower_unary(expression);

                case Node::Tag::Binary:
                {
                    const Inst::Tag op = binary_opcode(
                        ast_.token(ast_.mainToken(expression)).tag);
                    const InstRef lhs = lower_expr(data.node_and_node.lhs);
                    const InstRef rhs = lower_expr(data.node_and_node.rhs);
                    if (op == Inst::Tag::invalid)
                    {
                        return lhs;
                    }
                    return builder_.bin_op(op, lhs, rhs);
                }

                case Node::Tag::Assign:
                    return lower_assignment(expression);

                case Node::Tag::Call:
                {
                    const InstRef callee = lower_expr(data.call.callee);
                    const ast::IndexList args =
                        ast_.extra(data.call.args, data.call.arg_count);
                    std::vector<InstRef> arguments;
                    arguments.reserve(args.size());
                    for (const Node::NIndex arg : args)
                    {
                        arguments.push_back(lower_expr(arg));
                    }
                    return builder_.call(callee, arguments);
                }

                case Node::Tag::FieldAccess:
                case Node::Tag::IndexExpr:
                    return builder_.load(lower_place(expression));

                case Node::Tag::ArrayInit:
                    return lower_aggregate(data.extra_data.at,
                                           data.extra_data.count);

                case Node::Tag::StructInit:
                {
                    const ast::IndexList fields = ast_.extra(
                        data.struct_init.fields,
                        data.struct_init.field_count * 2);
                    std::vector<InstRef> elements;
                    elements.reserve(fields.size() / 2);
                    for (std::size_t index = 1; index < fields.size();
                         index += 2)
                    {
                        elements.push_back(lower_expr(fields[index]));
                    }
                    return builder_.aggregate_init(elements);
                }

                case Node::Tag::TypeName:
                case Node::Tag::TypeArray:
                case Node::Tag::TypePointer:
                case Node::Tag::TypeFn:
                    return builder_.symbol(type_text(expression));

                case Node::Tag::Malformed:
                    return builder_.int_lit(0);

                default:
                    return builder_.int_lit(0);
                }
            }

            /**
             * @brief Lowers an expression as a storage place.
             *
             * @param[in] expression Place-shaped expression.
             * @return Place reference, or a value reference when no place form
             *         exists.
             */
            InstRef lower_place(Node::NIndex expression)
            {
                if (!is_node(ast_, expression))
                {
                    return builder_.int_lit(0);
                }

                const Node::Data &data = ast_.data(expression);
                switch (ast_.tag(expression))
                {
                case Node::Tag::Identifier:
                {
                    const std::string name = node_text(expression);
                    if (const auto binding = lookup(name); binding.has_value())
                    {
                        return binding->place;
                    }
                    return builder_.symbol(name);
                }

                case Node::Tag::FieldAccess:
                {
                    const InstRef base =
                        lower_place(data.field_access.base);
                    return builder_.field_access(base, 0);
                }

                case Node::Tag::IndexExpr:
                {
                    const InstRef base =
                        lower_place(data.node_and_node.lhs);
                    const InstRef index =
                        lower_expr(data.node_and_node.rhs);
                    return builder_.index(base, index);
                }

                case Node::Tag::Unary:
                    if (ast_.token(ast_.mainToken(expression)).tag ==
                        Token::Tag::T_MUL)
                    {
                        return builder_.unary_op(Inst::Tag::deref,
                                                 lower_expr(data.lhs));
                    }
                    break;

                default:
                    break;
                }

                return lower_expr(expression);
            }

            /**
             * @brief Lowers a unary expression.
             *
             * @param[in] expression Unary node.
             * @return Emitted value reference.
             */
            InstRef lower_unary(Node::NIndex expression)
            {
                const Node::Data &data = ast_.data(expression);
                const Token::Tag tag =
                    ast_.token(ast_.mainToken(expression)).tag;
                const InstRef operand = lower_expr(data.lhs);

                switch (tag)
                {
                case Token::Tag::T_MINUS:
                    return builder_.unary_op(Inst::Tag::neg, operand);
                case Token::Tag::T_NOT:
                    return builder_.unary_op(Inst::Tag::not_, operand);
                case Token::Tag::T_BITNOT:
                    return builder_.unary_op(Inst::Tag::bit_not, operand);
                case Token::Tag::T_BITAND:
                    return builder_.unary_op(Inst::Tag::addr_of,
                                             lower_place(data.lhs));
                case Token::Tag::T_MUL:
                    return builder_.unary_op(Inst::Tag::deref, operand);
                case Token::Tag::T_PLUS:
                case Token::Tag::T_INC:
                case Token::Tag::T_DEC:
                default:
                    return operand;
                }
            }

            /**
             * @brief Lowers an assignment expression.
             *
             * @param[in] expression Assignment node.
             * @return Assigned value reference.
             */
            InstRef lower_assignment(Node::NIndex expression)
            {
                const Node::Data &data = ast_.data(expression);
                const Token::Tag tag =
                    ast_.token(ast_.mainToken(expression)).tag;
                const InstRef place = lower_place(data.node_and_node.lhs);
                const InstRef rhs = lower_expr(data.node_and_node.rhs);

                InstRef value = rhs;
                if (tag != Token::Tag::T_ASSIGN)
                {
                    const Inst::Tag op = compound_opcode(tag);
                    if (op != Inst::Tag::invalid)
                    {
                        value = builder_.bin_op(op,
                                                builder_.load(place), rhs);
                    }
                }

                (void)builder_.store(place, value);
                return value;
            }

            /**
             * @brief Lowers an aggregate element list.
             *
             * @param[in] at First element in `extra_data`.
             * @param[in] count Number of elements.
             * @return Aggregate value reference.
             */
            InstRef lower_aggregate(Node::EIndex at, std::uint32_t count)
            {
                const ast::IndexList elements = ast_.extra(at, count);
                std::vector<InstRef> values;
                values.reserve(elements.size());
                for (const Node::NIndex element : elements)
                {
                    values.push_back(lower_expr(element));
                }
                return builder_.aggregate_init(values);
            }

            /**
             * @brief Lowers an integer literal.
             *
             * @param[in] expression Literal node.
             * @return Integer literal reference.
             */
            InstRef lower_int_literal(Node::NIndex expression)
            {
                const std::string_view text = ast_.tokenText(
                    ast_.mainToken(expression));
                const std::optional<parser::IntegerLiteral> literal =
                    parser::parseIntegerLiteral(text);
                if (!literal.has_value())
                {
                    return builder_.int_lit(0);
                }
                return builder_.int_lit(
                    static_cast<std::int64_t>(literal->value));
            }

            /**
             * @brief Lowers a floating-point literal.
             *
             * @param[in] expression Literal node.
             * @return Floating literal reference.
             */
            InstRef lower_float_literal(Node::NIndex expression)
            {
                const std::string_view text = ast_.tokenText(
                    ast_.mainToken(expression));
                const std::optional<parser::FloatLiteral> literal =
                    parser::parseFloatLiteral(text);
                if (!literal.has_value())
                {
                    return builder_.float_lit(0.0);
                }
                return builder_.float_lit(literal->value);
            }

            /**
             * @brief Lowers a string literal.
             *
             * @param[in] expression Literal node.
             * @return String literal reference.
             */
            InstRef lower_string_literal(Node::NIndex expression)
            {
                const std::string_view text = ast_.tokenText(
                    ast_.mainToken(expression));
                const std::optional<std::string> decoded =
                    parser::decodeStringLiteral(text);
                return builder_.string_lit(decoded.value_or(std::string{}));
            }

            /**
             * @brief Lowers a character literal.
             *
             * @param[in] expression Literal node.
             * @return Character literal reference.
             */
            InstRef lower_char_literal(Node::NIndex expression)
            {
                const std::string_view text = ast_.tokenText(
                    ast_.mainToken(expression));
                const std::optional<char32_t> decoded =
                    parser::decodeCharLiteral(text);
                return builder_.char_lit(
                    static_cast<std::uint32_t>(decoded.value_or(U'\0')));
            }

            /**
             * @brief Returns the source spelling of a node's main token.
             *
             * @param[in] node Node to inspect.
             * @return Token spelling, or an empty string.
             */
            [[nodiscard]] std::string node_text(Node::NIndex node) const
            {
                if (!is_node(ast_, node))
                {
                    return {};
                }
                return std::string(ast_.tokenText(ast_.mainToken(node)));
            }

            /**
             * @brief Returns the source spelling of a type annotation.
             *
             * @param[in] node Type node, or `NNull`.
             * @return Source slice covering the type, or an empty string.
             */
            [[nodiscard]] std::string type_text(Node::NIndex node) const
            {
                if (!is_node(ast_, node))
                {
                    return {};
                }

                const core::SourceSpan span = ast_.span(node);
                if (span.start_offset >= span.end_offset ||
                    span.end_offset > ast_.source.size())
                {
                    return node_text(node);
                }
                return ast_.source.substr(span.start_offset,
                                          span.end_offset - span.start_offset);
            }

            /**
             * @brief Returns the statements owned by a block node.
             *
             * @param[in] block Block node.
             * @return Statement indices in source order.
             */
            [[nodiscard]] std::vector<Node::NIndex>
            block_statements(Node::NIndex block) const
            {
                std::vector<Node::NIndex> result;
                if (!is_tag(ast_, block, Node::Tag::Block))
                {
                    return result;
                }

                const Node::Data &data = ast_.data(block);
                const ast::IndexList statements =
                    ast_.extra(data.extra_data.at, data.extra_data.count);
                result.reserve(statements.size());
                for (const Node::NIndex statement : statements)
                {
                    result.push_back(statement);
                }
                return result;
            }

            /**
             * @brief Returns the statement list represented by a body node.
             *
             * @param[in] body Block node, single statement node, or `NNull`.
             * @return Statement indices in source order.
             */
            [[nodiscard]] std::vector<Node::NIndex>
            body_statements(Node::NIndex body) const
            {
                if (!is_node(ast_, body))
                {
                    return {};
                }
                if (is_tag(ast_, body, Node::Tag::Block))
                {
                    return block_statements(body);
                }
                return {body};
            }

            /// @brief Pushes a new local scope.
            void push_scope() { scopes_.emplace_back(); }

            /// @brief Pops the innermost local scope.
            void pop_scope()
            {
                if (scopes_.size() > 1)
                {
                    scopes_.pop_back();
                }
            }

            /**
             * @brief Binds a name in the innermost scope.
             *
             * @param[in] name Binding spelling.
             * @param[in] place Storage-place reference.
             */
            void bind(std::string name, InstRef place, bool is_place = true)
            {
                if (!scopes_.empty())
                {
                    scopes_.back()[std::move(name)] = Binding{place, is_place};
                }
            }

            /**
             * @brief Looks up a binding in the active scopes.
             *
             * @param[in] name Binding spelling.
             * @return Binding when found.
             */
            [[nodiscard]] std::optional<Binding>
            lookup(std::string_view name) const
            {
                for (auto scope = scopes_.rbegin(); scope != scopes_.rend();
                     ++scope)
                {
                    const auto found = scope->find(std::string(name));
                    if (found != scope->end())
                    {
                        return found->second;
                    }
                }
                return std::nullopt;
            }

            const ast::AST &ast_;            ///< Source tree, borrowed.
            CIR &cir_;                       ///< Destination representation.
            Builder builder_;                ///< Instruction emitter.
            std::vector<Scope> scopes_;      ///< Lexical binding scopes.
            std::vector<LoopTargets> loops_; ///< Active loop targets.
        };
    } // namespace

    Lowerer::Lowerer(const ast::AST &ast, CIR &cir, support::InternPool *pool)
        : ast_(ast), cir_(cir), pool_(pool)
    {
    }

    void Lowerer::lower()
    {
        (void)pool_;
        LoweringContext context(ast_, cir_);
        context.lower();
    }
} // namespace cora::cir
