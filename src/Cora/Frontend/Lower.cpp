#include <Cora/Frontend/Lower.h>
#include <Cora/Support/ImportSyntax.h>

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdlib>
#include <limits>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace cora::frontend
{
    namespace
    {
        using Node = ast::Node;
        constexpr Node::NIndex NNull = Node::NNull;
        constexpr Node::TIndex TNull = Node::TNull;

        struct FunctionInfo
        {
            std::string name;
            cir::BIndex body = cir::BNull;
            cir::TIndex return_type = cir::TNull;
            std::vector<cir::TIndex> param_types;
            std::vector<std::string> param_names;
        };

        class Lowerer final
        {
          public:
            explicit Lowerer(LowerResult &result)
                : m_result(result), m_cir(result.cir)
            {
            }

            void run(const std::vector<SourceUnit> &units)
            {
                for (const SourceUnit &unit : units)
                {
                    if (unit.ast != nullptr)
                        collectSignatures(unit);
                }
                for (const SourceUnit &unit : units)
                {
                    if (unit.ast != nullptr)
                        lowerUnit(unit);
                }
            }

          private:
            static bool isComparison(Token::Tag tag) noexcept
            {
                switch (tag)
                {
                case Token::Tag::T_EQ:
                case Token::Tag::T_NEQ:
                case Token::Tag::T_LT:
                case Token::Tag::T_GT:
                case Token::Tag::T_LTEQ:
                case Token::Tag::T_GTEQ:
                case Token::Tag::T_ANDAND:
                case Token::Tag::T_OROR:
                    return true;
                default:
                    return false;
                }
            }

            static std::string stripNumericSeparators(std::string_view text)
            {
                std::string result;
                result.reserve(text.size());
                for (const char character : text)
                {
                    if (character != '_')
                        result.push_back(character);
                }
                return result;
            }

            static std::string unquote(std::string_view text)
            {
                if (text.size() >= 2 &&
                    ((text.front() == '"' && text.back() == '"') ||
                     (text.front() == '\'' && text.back() == '\'')))
                {
                    text.remove_prefix(1);
                    text.remove_suffix(1);
                }
                std::string result;
                result.reserve(text.size());
                for (std::size_t index = 0; index < text.size(); ++index)
                {
                    const char character = text[index];
                    if (character != '\\' || index + 1 >= text.size())
                    {
                        result.push_back(character);
                        continue;
                    }
                    const char escaped = text[++index];
                    switch (escaped)
                    {
                    case 'n':
                        result.push_back('\n');
                        break;
                    case 'r':
                        result.push_back('\r');
                        break;
                    case 't':
                        result.push_back('\t');
                        break;
                    case '0':
                        result.push_back('\0');
                        break;
                    case '\\':
                        result.push_back('\\');
                        break;
                    case '\'':
                        result.push_back('\'');
                        break;
                    case '"':
                        result.push_back('"');
                        break;
                    default:
                        result.push_back(escaped);
                        break;
                    }
                }
                return result;
            }

            static std::int64_t parseInteger(std::string_view text)
            {
                std::string value = stripNumericSeparators(text);
                if (value.empty())
                    return 0;
                bool negative = false;
                std::size_t offset = 0;
                if (value[0] == '-')
                {
                    negative = true;
                    offset = 1;
                }
                else if (value[0] == '+')
                {
                    offset = 1;
                }
                int base = 10;
                if (offset + 1 < value.size() && value[offset] == '0')
                {
                    const char prefix = value[offset + 1];
                    if (prefix == 'x' || prefix == 'X')
                    {
                        base = 16;
                        offset += 2;
                    }
                    else if (prefix == 'b' || prefix == 'B')
                    {
                        base = 2;
                        offset += 2;
                    }
                    else if (prefix == 'o' || prefix == 'O')
                    {
                        base = 8;
                        offset += 2;
                    }
                }
                std::uint64_t magnitude = 0;
                for (; offset < value.size(); ++offset)
                {
                    const char character = value[offset];
                    if (character == 'u' || character == 'U' || character == 'i' ||
                        character == 'I' || character == 'l' || character == 'L')
                        break;
                    unsigned digit = 0;
                    if (character >= '0' && character <= '9')
                        digit = static_cast<unsigned>(character - '0');
                    else if (character >= 'a' && character <= 'f')
                        digit = static_cast<unsigned>(character - 'a' + 10);
                    else if (character >= 'A' && character <= 'F')
                        digit = static_cast<unsigned>(character - 'A' + 10);
                    else
                        break;
                    if (digit >= static_cast<unsigned>(base))
                        break;
                    magnitude = magnitude * static_cast<unsigned>(base) + digit;
                }
                if (negative)
                    return -static_cast<std::int64_t>(magnitude);
                return static_cast<std::int64_t>(magnitude);
            }

            static double parseFloat(std::string_view text)
            {
                const std::string value = stripNumericSeparators(text);
                char *end = nullptr;
                errno = 0;
                const double parsed = std::strtod(value.c_str(), &end);
                return end == value.c_str() ? 0.0 : parsed;
            }

            [[nodiscard]] std::string text(const ast::AST &ast,
                                           Node::TIndex token) const
            {
                if (token == TNull)
                    return {};
                return std::string(ast.tokenText(token));
            }

            [[nodiscard]] cir::TIndex internNamed(std::string_view name)
            {
                if (name.empty())
                    return cir::TNull;
                const std::string key(name);
                const auto existing = m_named_types.find(key);
                if (existing != m_named_types.end())
                    return existing->second;

                cir::TypeRefInfo type;
                type.kind = cir::TypeRefKind::Named;
                type.name = m_cir.internString(name);
                const cir::TIndex index = m_cir.addType(std::move(type));
                m_named_types.emplace(key, index);
                return index;
            }

            [[nodiscard]] cir::TIndex boolType() { return internNamed("bool"); }
            [[nodiscard]] cir::TIndex intType() { return internNamed("i32"); }

            [[nodiscard]] cir::TIndex lowerType(const ast::AST &ast,
                                                Node::NIndex node)
            {
                if (node == NNull)
                    return cir::TNull;

                auto &cache = m_type_cache[&ast];
                const auto cached = cache.find(node);
                if (cached != cache.end())
                    return cached->second;

                cir::TIndex result = cir::TNull;
                const Node value = ast.node(node);
                switch (value.tag)
                {
                case Node::Tag::TypeName:
                    result = internNamed(text(ast, value.main_token));
                    break;
                case Node::Tag::TypePointer:
                {
                    const cir::TIndex element =
                        lowerType(ast, ast.data(node).lhs);
                    if (element != cir::TNull)
                    {
                        const std::string key =
                            "p:" + std::to_string(element);
                        const auto existing = m_composite_types.find(key);
                        if (existing != m_composite_types.end())
                        {
                            result = existing->second;
                        }
                        else
                        {
                            cir::TypeRefInfo type;
                            type.kind = cir::TypeRefKind::Pointer;
                            type.element = element;
                            type.span = ast.span(node);
                            result = m_cir.addType(std::move(type));
                            m_composite_types.emplace(key, result);
                        }
                    }
                    break;
                }
                case Node::Tag::TypeArray:
                {
                    const Node::NIndex element_node =
                        ast.data(node).node_and_node.lhs;
                    const Node::NIndex length_node =
                        ast.data(node).node_and_node.rhs;
                    const cir::TIndex element = lowerType(ast, element_node);
                    std::uint64_t length = 0;
                    if (length_node != NNull)
                        length = static_cast<std::uint64_t>(
                            parseInteger(text(ast, ast.mainToken(length_node))));
                    if (element != cir::TNull)
                    {
                        const std::string key = "a:" + std::to_string(element) +
                                                ":" + std::to_string(length);
                        const auto existing = m_composite_types.find(key);
                        if (existing != m_composite_types.end())
                        {
                            result = existing->second;
                        }
                        else
                        {
                            cir::TypeRefInfo type;
                            type.kind = cir::TypeRefKind::Array;
                            type.element = element;
                            type.length = length;
                            type.span = ast.span(node);
                            result = m_cir.addType(std::move(type));
                            m_composite_types.emplace(key, result);
                        }
                    }
                    break;
                }
                case Node::Tag::TypeFn:
                {
                    cir::TypeRefInfo type;
                    type.kind = cir::TypeRefKind::Function;
                    for (const Node::NIndex param : ast.parameters(node))
                        type.params.push_back(
                            lowerType(ast, ast.paramType(param)));
                    type.result = lowerType(ast, ast.returnType(node));
                    type.span = ast.span(node);
                    result = m_cir.addType(std::move(type));
                    break;
                }
                case Node::Tag::Malformed:
                    break;
                default:
                    result = lowerType(ast, value.data.lhs);
                    break;
                }

                cache.emplace(node, result);
                return result;
            }

            void error(const std::string &message)
            {
                m_result.errors.push_back(m_current_path.empty()
                                              ? message
                                              : m_current_path + ": " + message);
            }

            [[nodiscard]] cir::IIndex addInstruction(cir::Inst inst,
                                                     core::SourceSpan span)
            {
                inst.span = span;
                return m_current_body != nullptr
                           ? m_current_body->add(inst)
                           : cir::INull;
            }

            [[nodiscard]] cir::TIndex typeOf(cir::IIndex index) const
            {
                if (index == cir::INull || m_current_body == nullptr ||
                    index >= m_current_body->insts.size())
                    return cir::TNull;
                return m_current_body->insts[index].type_ref;
            }

            [[nodiscard]] bool isScopeAccess(const ast::AST &ast,
                                             Node::NIndex node) const
            {
                if (node == NNull ||
                    ast.tag(node) != Node::Tag::FieldAccess)
                    return false;
                const Node field_access = ast.node(node);
                const core::SourceSpan base =
                    ast.span(field_access.data.field_access.base);
                const core::SourceSpan field =
                    ast.tokenSpan(field_access.data.field_access.field);
                if (base.file_id == core::INVALID_FILE_ID ||
                    field.file_id != base.file_id ||
                    field.start_offset < base.end_offset ||
                    field.start_offset > ast.source.size())
                    return false;
                const std::string_view separator =
                    std::string_view(ast.source).substr(base.end_offset, field.start_offset - base.end_offset);
                return separator.find("::") != std::string_view::npos;
            }

            [[nodiscard]] cir::TIndex fieldType(cir::TIndex base_type,
                                                std::string_view field) const
            {
                if (base_type == cir::TNull ||
                    base_type >= m_cir.types.size())
                    return cir::TNull;
                const cir::TypeRefInfo &type = m_cir.types[base_type];
                if (type.kind != cir::TypeRefKind::Named)
                    return cir::TNull;
                const std::string_view type_name = m_cir.string(type.name);
                for (const cir::Body &body : m_cir.bodies)
                {
                    if (body.name != type_name)
                        continue;
                    for (const cir::Field &member : body.fields)
                    {
                        if (m_cir.string(member.name) == field)
                            return member.type_ref;
                    }
                }
                return cir::TNull;
            }

            void pushScope() { m_scopes.emplace_back(); }
            void popScope()
            {
                if (!m_scopes.empty())
                    m_scopes.pop_back();
            }
            void declareLocal(const std::string &name, cir::TIndex type)
            {
                if (!m_scopes.empty())
                    m_scopes.back()[name] = type;
            }
            [[nodiscard]] cir::TIndex lookupLocal(const std::string &name) const
            {
                for (auto scope = m_scopes.rbegin(); scope != m_scopes.rend();
                     ++scope)
                {
                    const auto found = scope->find(name);
                    if (found != scope->end())
                        return found->second;
                }
                return cir::TNull;
            }

            void collectSignatures(const SourceUnit &unit)
            {
                m_current_path = unit.path;
                const ast::AST &ast = *unit.ast;
                if (ast.root == NNull)
                    return;
                const auto &root = ast.data(ast.root);
                const ast::IndexList decls =
                    ast.extra(root.extra_data.at, root.extra_data.count);
                for (const Node::NIndex decl : decls)
                {
                    if (ast.tag(decl) == Node::Tag::ImportDecl)
                    {
                        const cir::TIndex token = ast.mainToken(decl);
                        const support::ImportSyntax import =
                            support::parse_import_syntax(ast.tokenText(token));
                        if (import.valid)
                        {
                            cir::CIR::Import lowered_import;
                            lowered_import.module = import.module;
                            lowered_import.symbols = import.symbols;
                            m_cir.imports.push_back(std::move(lowered_import));
                        }
                        continue;
                    }
                    if (ast.tag(decl) == Node::Tag::FnDecl)
                    {
                        collectFunctionSignature(ast, decl);
                        continue;
                    }
                    if (ast.tag(decl) != Node::Tag::StructDecl)
                        continue;

                    const std::string name = text(ast, ast.mainToken(decl));
                    if (name.empty())
                    {
                        error("struct declaration is missing a name");
                        continue;
                    }

                    const cir::BIndex struct_index = m_cir.addBody(name);
                    const ast::IndexList members = ast.extra(
                        ast.data(decl).extra_data.at,
                        ast.data(decl).extra_data.count);
                    for (const Node::NIndex member : members)
                    {
                        if (ast.tag(member) == Node::Tag::FieldDecl)
                        {
                            const Node field = ast.node(member);
                            cir::Field lowered_field;
                            lowered_field.name =
                                m_cir.internString(text(ast, field.main_token));
                            lowered_field.type_ref =
                                lowerType(ast, field.data.let_decl.type);
                            lowered_field.span = ast.span(member);
                            m_cir.bodies[struct_index].fields.push_back(
                                lowered_field);
                        }
                        else if (ast.tag(member) == Node::Tag::FnDecl)
                        {
                            collectFunctionSignature(ast, member);
                        }
                    }
                }
            }

            void collectFunctionSignature(const ast::AST &ast,
                                          Node::NIndex declaration)
            {
                const std::string name =
                    text(ast, ast.mainToken(declaration));
                if (name.empty())
                {
                    error("function declaration is missing a name");
                    return;
                }
                if (m_functions.find(name) != m_functions.end())
                {
                    error("duplicate function '" + name + "'");
                    return;
                }

                FunctionInfo info;
                info.name = name;
                for (const Node::NIndex param : ast.parameters(declaration))
                {
                    info.param_names.push_back(
                        text(ast, ast.mainToken(param)));
                    info.param_types.push_back(
                        lowerType(ast, ast.paramType(param)));
                }
                info.return_type =
                    lowerType(ast, ast.returnType(declaration));
                info.body = m_cir.addBody(name);
                cir::Body &body = m_cir.bodies[info.body];
                body.is_function = true;
                body.return_type = info.return_type;
                body.is_extern =
                    ast.data(declaration).fn_decl.body == NNull;
                for (std::size_t index = 0;
                     index < info.param_names.size(); ++index)
                {
                    cir::Param param;
                    param.name = m_cir.internString(info.param_names[index]);
                    param.type_ref = info.param_types[index];
                    param.span = ast.span(declaration);
                    body.params.push_back(param);
                }
                m_functions.emplace(name, std::move(info));
            }

            void lowerUnit(const SourceUnit &unit)
            {
                m_current_path = unit.path;
                const ast::AST &ast = *unit.ast;
                if (ast.root == NNull)
                    return;
                const auto &root = ast.data(ast.root);
                const ast::IndexList decls =
                    ast.extra(root.extra_data.at, root.extra_data.count);
                for (const Node::NIndex decl : decls)
                {
                    if (ast.tag(decl) == Node::Tag::FnDecl)
                    {
                        lowerFunction(ast, decl);
                        continue;
                    }
                    if (ast.tag(decl) != Node::Tag::StructDecl)
                        continue;
                    const ast::IndexList members = ast.extra(
                        ast.data(decl).extra_data.at,
                        ast.data(decl).extra_data.count);
                    for (const Node::NIndex member : members)
                    {
                        if (ast.tag(member) == Node::Tag::FnDecl)
                            lowerFunction(ast, member);
                    }
                }
            }

            void lowerFunction(const ast::AST &ast, Node::NIndex decl)
            {
                const std::string name = text(ast, ast.mainToken(decl));
                const auto found = m_functions.find(name);
                if (found == m_functions.end())
                    return;
                const FunctionInfo &info = found->second;
                if (info.body == cir::BNull ||
                    info.body >= m_cir.bodies.size())
                    return;

                m_current_body = &m_cir.bodies[info.body];
                m_scopes.clear();
                pushScope();
                for (std::size_t index = 0; index < info.param_names.size();
                     ++index)
                {
                    declareLocal(info.param_names[index],
                                 index < info.param_types.size()
                                     ? info.param_types[index]
                                     : cir::TNull);
                }

                const Node::NIndex body_node = ast.data(decl).fn_decl.body;
                if (body_node != NNull && ast.tag(body_node) != Node::Tag::Malformed)
                {
                    const cir::IIndex root = lowerStatement(ast, body_node);
                    if (root != cir::INull)
                        m_current_body->roots.push_back(root);
                }

                popScope();
                m_current_body = nullptr;
            }

            [[nodiscard]] cir::IIndex lowerStatement(const ast::AST &ast,
                                                     Node::NIndex node)
            {
                if (node == NNull || m_current_body == nullptr)
                    return cir::INull;

                const Node value = ast.node(node);
                const core::SourceSpan span = ast.span(node);
                switch (value.tag)
                {
                case Node::Tag::Block:
                {
                    pushScope();
                    std::vector<std::uint32_t> children;
                    const ast::IndexList statements = ast.extra(
                        value.data.extra_data.at, value.data.extra_data.count);
                    for (const Node::NIndex statement : statements)
                    {
                        const cir::IIndex child = lowerStatement(ast, statement);
                        if (child != cir::INull)
                            children.push_back(child);
                    }
                    popScope();

                    cir::Inst inst;
                    inst.tag = cir::Tag::Block;
                    inst.extra = m_current_body->addList(children);
                    inst.extra_count =
                        static_cast<std::uint32_t>(children.size());
                    return addInstruction(inst, span);
                }
                case Node::Tag::LetDecl:
                case Node::Tag::ConstDecl:
                {
                    const auto &data = value.data.let_decl;
                    const std::string name = text(ast, value.main_token);
                    const cir::IIndex initializer =
                        data.init == NNull ? cir::INull
                                           : lowerExpression(ast, data.init);
                    const cir::TIndex declared =
                        data.type == NNull ? cir::TNull
                                           : lowerType(ast, data.type);
                    const cir::TIndex inferred =
                        declared != cir::TNull ? declared : typeOf(initializer);

                    cir::Inst inst;
                    inst.tag = cir::Tag::LetDecl;
                    inst.name = m_cir.internString(name);
                    inst.type_ref = inferred;
                    inst.a = initializer;
                    inst.b = initializer;
                    if (value.tag == Node::Tag::ConstDecl)
                        inst.flags |= cir::CIR_FLAG_CONST;
                    else
                        inst.flags |= cir::CIR_FLAG_MUTABLE;
                    const cir::IIndex result = addInstruction(inst, span);
                    declareLocal(name, inferred);
                    return result;
                }
                case Node::Tag::ExprStmt:
                {
                    cir::Inst inst;
                    inst.tag = cir::Tag::ExprStmt;
                    inst.a = lowerExpression(ast, value.data.lhs);
                    return addInstruction(inst, span);
                }
                case Node::Tag::Return:
                {
                    cir::Inst inst;
                    inst.tag = cir::Tag::Return;
                    inst.a = value.data.lhs == NNull
                                 ? cir::INull
                                 : lowerExpression(ast, value.data.lhs);
                    if (value.data.lhs == NNull)
                        inst.flags |= cir::CIR_FLAG_BARE_RETURN;
                    return addInstruction(inst, span);
                }
                case Node::Tag::IfSimple:
                {
                    cir::Inst inst;
                    inst.tag = cir::Tag::If;
                    inst.a = lowerExpression(ast, value.data.cond_then.cond);
                    inst.b = lowerStatement(ast, value.data.cond_then.then_body);
                    return addInstruction(inst, span);
                }
                case Node::Tag::IfFull:
                {
                    cir::Inst inst;
                    inst.tag = cir::Tag::If;
                    inst.a = lowerExpression(ast, value.data.cond_then_else.cond);
                    inst.b = lowerStatement(ast, value.data.cond_then_else.then_body);
                    inst.c = lowerStatement(ast, value.data.cond_then_else.else_body);
                    return addInstruction(inst, span);
                }
                case Node::Tag::While:
                {
                    cir::Inst inst;
                    inst.tag = cir::Tag::While;
                    inst.a = lowerExpression(ast, value.data.cond_then.cond);
                    inst.b = lowerStatement(ast, value.data.cond_then.then_body);
                    return addInstruction(inst, span);
                }
                case Node::Tag::ForC:
                {
                    std::vector<std::uint32_t> parts;
                    const ast::IndexList list = ast.extra(
                        value.data.for_c.parts, value.data.for_c.part_count);
                    for (const Node::NIndex part : list)
                    {
                        if (part == NNull)
                        {
                            parts.push_back(cir::INull);
                            continue;
                        }
                        parts.push_back(ast.tag(part) == Node::Tag::LetDecl ||
                                                ast.tag(part) == Node::Tag::ConstDecl
                                            ? lowerStatement(ast, part)
                                            : lowerExpression(ast, part));
                    }
                    cir::Inst inst;
                    inst.tag = cir::Tag::ForC;
                    inst.extra = m_current_body->addList(parts);
                    inst.extra_count = static_cast<std::uint32_t>(parts.size());
                    inst.a = lowerStatement(ast, value.data.for_c.body);
                    return addInstruction(inst, span);
                }
                case Node::Tag::ForRange:
                {
                    cir::Inst inst;
                    inst.tag = cir::Tag::ForRange;
                    if (value.data.for_range.binding != NNull)
                    {
                        const Node binding = ast.node(value.data.for_range.binding);
                        const std::string name =
                            text(ast, binding.main_token);
                        inst.name = m_cir.internString(name);
                    }
                    inst.a = lowerExpression(ast, value.data.for_range.iterable);
                    inst.b = lowerStatement(ast, value.data.for_range.body);
                    return addInstruction(inst, span);
                }
                case Node::Tag::Break:
                {
                    cir::Inst inst;
                    inst.tag = cir::Tag::Break;
                    return addInstruction(inst, span);
                }
                case Node::Tag::Continue:
                {
                    cir::Inst inst;
                    inst.tag = cir::Tag::Continue;
                    return addInstruction(inst, span);
                }
                case Node::Tag::Defer:
                {
                    cir::Inst inst;
                    inst.tag = cir::Tag::Defer;
                    inst.a = lowerStatement(ast, value.data.lhs);
                    return addInstruction(inst, span);
                }
                default:
                    return lowerExpression(ast, node);
                }
            }

            [[nodiscard]] cir::IIndex makeIdentifier(const std::string &name,
                                                     cir::TIndex type,
                                                     core::SourceSpan span)
            {
                cir::Inst inst;
                inst.tag = cir::Tag::Identifier;
                inst.name = m_cir.internString(name);
                inst.type_ref = type;
                return addInstruction(inst, span);
            }

            [[nodiscard]] cir::IIndex lowerExpression(const ast::AST &ast,
                                                      Node::NIndex node)
            {
                if (node == NNull || m_current_body == nullptr)
                    return cir::INull;

                const Node value = ast.node(node);
                const core::SourceSpan span = ast.span(node);
                switch (value.tag)
                {
                case Node::Tag::Identifier:
                {
                    const std::string name = text(ast, value.main_token);
                    const cir::TIndex type = lookupLocal(name);
                    if (type == cir::TNull &&
                        m_functions.find(name) == m_functions.end())
                        error("unresolved name '" + name + "'");
                    return makeIdentifier(name, type, span);
                }
                case Node::Tag::IntLit:
                {
                    cir::Inst inst;
                    inst.tag = cir::Tag::IntLit;
                    inst.int_value =
                        parseInteger(text(ast, value.main_token));
                    inst.type_ref = intType();
                    return addInstruction(inst, span);
                }
                case Node::Tag::FloatLit:
                {
                    cir::Inst inst;
                    inst.tag = cir::Tag::FloatLit;
                    inst.float_value =
                        parseFloat(text(ast, value.main_token));
                    inst.type_ref = internNamed("f64");
                    return addInstruction(inst, span);
                }
                case Node::Tag::StringLit:
                {
                    cir::Inst inst;
                    inst.tag = cir::Tag::StringLit;
                    inst.name = m_cir.internString(
                        unquote(text(ast, value.main_token)));
                    inst.type_ref = internNamed("string");
                    return addInstruction(inst, span);
                }
                case Node::Tag::CharLit:
                {
                    const std::string decoded =
                        unquote(text(ast, value.main_token));
                    cir::Inst inst;
                    inst.tag = cir::Tag::CharLit;
                    inst.int_value = decoded.empty()
                                         ? 0
                                         : static_cast<std::int64_t>(
                                               static_cast<unsigned char>(
                                                   decoded.front()));
                    inst.type_ref = internNamed("char");
                    return addInstruction(inst, span);
                }
                case Node::Tag::BoolLit:
                {
                    cir::Inst inst;
                    inst.tag = cir::Tag::BoolLit;
                    inst.bool_value =
                        text(ast, value.main_token) == "true";
                    inst.type_ref = boolType();
                    return addInstruction(inst, span);
                }
                case Node::Tag::NullLit:
                {
                    cir::Inst inst;
                    inst.tag = cir::Tag::NullLit;
                    inst.type_ref = internNamed("null");
                    return addInstruction(inst, span);
                }
                case Node::Tag::Paren:
                {
                    cir::Inst inst;
                    inst.tag = cir::Tag::Paren;
                    inst.a = lowerExpression(ast, value.data.lhs);
                    inst.type_ref = typeOf(inst.a);
                    return addInstruction(inst, span);
                }
                case Node::Tag::Unary:
                {
                    cir::Inst inst;
                    inst.tag = cir::Tag::Unary;
                    inst.op = ast.token(ast.mainToken(node)).tag;
                    inst.a = lowerExpression(ast, value.data.lhs);
                    inst.type_ref = inst.op == Token::Tag::T_NOT
                                        ? boolType()
                                        : typeOf(inst.a);
                    return addInstruction(inst, span);
                }
                case Node::Tag::Binary:
                {
                    cir::Inst inst;
                    inst.tag = cir::Tag::Binary;
                    inst.op = ast.token(ast.mainToken(node)).tag;
                    inst.a = lowerExpression(ast, value.data.node_and_node.lhs);
                    inst.b = lowerExpression(ast, value.data.node_and_node.rhs);
                    if (isComparison(inst.op))
                        inst.type_ref = boolType();
                    else if (typeOf(inst.a) != cir::TNull)
                        inst.type_ref = typeOf(inst.a);
                    else
                        inst.type_ref = typeOf(inst.b);
                    return addInstruction(inst, span);
                }
                case Node::Tag::Assign:
                {
                    cir::Inst inst;
                    inst.tag = cir::Tag::Assign;
                    inst.op = ast.token(ast.mainToken(node)).tag;
                    inst.a = lowerExpression(ast, value.data.node_and_node.lhs);
                    inst.b = lowerExpression(ast, value.data.node_and_node.rhs);
                    inst.type_ref = typeOf(inst.a);
                    return addInstruction(inst, span);
                }
                case Node::Tag::Call:
                {
                    cir::Inst inst;
                    inst.tag = cir::Tag::Call;
                    const Node::NIndex callee = value.data.call.callee;
                    std::string callee_name;
                    Node::NIndex receiver = NNull;
                    if (callee != NNull &&
                        ast.tag(callee) == Node::Tag::FieldAccess)
                    {
                        const Node field = ast.node(callee);
                        callee_name =
                            text(ast, field.data.field_access.field);
                        if (!isScopeAccess(ast, callee))
                            receiver = field.data.field_access.base;
                        inst.a = makeIdentifier(callee_name, cir::TNull, span);
                    }
                    else if (callee != NNull &&
                             ast.tag(callee) == Node::Tag::Identifier)
                    {
                        callee_name = text(ast, ast.mainToken(callee));
                        inst.a = makeIdentifier(callee_name, cir::TNull, span);
                    }
                    else
                    {
                        inst.a = lowerExpression(ast, callee);
                    }

                    std::vector<std::uint32_t> arguments;
                    if (receiver != NNull)
                        arguments.push_back(lowerExpression(ast, receiver));
                    const ast::IndexList args = ast.extra(
                        value.data.call.args, value.data.call.arg_count);
                    for (const Node::NIndex argument : args)
                        arguments.push_back(lowerExpression(ast, argument));
                    inst.extra = m_current_body->addList(arguments);
                    inst.extra_count =
                        static_cast<std::uint32_t>(arguments.size());

                    const auto found = m_functions.find(callee_name);
                    if (found == m_functions.end())
                    {
                        if (!callee_name.empty())
                            error("call to unknown function '" + callee_name +
                                  "'");
                    }
                    else
                    {
                        const FunctionInfo &info = found->second;
                        inst.type_ref = info.return_type;
                        if (arguments.size() != info.param_types.size())
                        {
                            error("function '" + callee_name +
                                  "' expects " +
                                  std::to_string(info.param_types.size()) +
                                  " argument(s), got " +
                                  std::to_string(arguments.size()));
                        }
                    }
                    return addInstruction(inst, span);
                }
                case Node::Tag::FieldAccess:
                {
                    cir::Inst inst;
                    inst.tag = cir::Tag::FieldAccess;
                    inst.a = lowerExpression(ast, value.data.field_access.base);
                    const std::string member_name =
                        text(ast, value.data.field_access.field);
                    inst.name = m_cir.internString(member_name);
                    inst.type_ref = fieldType(typeOf(inst.a), member_name);
                    return addInstruction(inst, span);
                }
                case Node::Tag::IndexExpr:
                {
                    cir::Inst inst;
                    inst.tag = cir::Tag::Index;
                    inst.a = lowerExpression(
                        ast, value.data.node_and_node.lhs);
                    inst.b = lowerExpression(
                        ast, value.data.node_and_node.rhs);
                    inst.type_ref = typeOf(inst.a);
                    return addInstruction(inst, span);
                }
                case Node::Tag::ArrayInit:
                {
                    std::vector<std::uint32_t> values;
                    const ast::IndexList items = ast.extra(
                        value.data.extra_data.at, value.data.extra_data.count);
                    for (const Node::NIndex item : items)
                        values.push_back(lowerExpression(ast, item));
                    cir::Inst inst;
                    inst.tag = cir::Tag::ArrayInit;
                    inst.extra = m_current_body->addList(values);
                    inst.extra_count =
                        static_cast<std::uint32_t>(values.size());
                    return addInstruction(inst, span);
                }
                case Node::Tag::StructInit:
                {
                    std::vector<std::uint32_t> fields;
                    const ast::IndexList items = ast.extra(
                        value.data.struct_init.fields,
                        value.data.struct_init.field_count * 2);
                    for (std::size_t index = 0; index + 1 < items.size();
                         index += 2)
                    {
                        fields.push_back(m_cir.internString(
                            text(ast, items[index])));
                        fields.push_back(lowerExpression(ast, items[index + 1]));
                    }
                    cir::Inst inst;
                    inst.tag = cir::Tag::StructInit;
                    if (value.data.struct_init.type != NNull)
                    {
                        const Node type =
                            ast.node(value.data.struct_init.type);
                        if (type.tag == Node::Tag::Identifier)
                        {
                            inst.name = m_cir.internString(
                                text(ast, type.main_token));
                            inst.type_ref = internNamed(
                                text(ast, type.main_token));
                        }
                    }
                    else if (m_current_body->return_type != cir::TNull)
                    {
                        inst.type_ref = m_current_body->return_type;
                        if (inst.type_ref < m_cir.types.size() &&
                            m_cir.types[inst.type_ref].kind ==
                                cir::TypeRefKind::Named)
                            inst.name = m_cir.types[inst.type_ref].name;
                    }
                    inst.extra = m_current_body->addList(fields);
                    inst.extra_count =
                        static_cast<std::uint32_t>(fields.size());
                    return addInstruction(inst, span);
                }
                case Node::Tag::TypeName:
                case Node::Tag::TypeArray:
                case Node::Tag::TypePointer:
                case Node::Tag::TypeFn:
                    return cir::INull;
                default:
                    error("unsupported expression");
                    return cir::INull;
                }
            }

            LowerResult &m_result;
            cir::CIR &m_cir;

            std::unordered_map<std::string, FunctionInfo> m_functions;
            std::unordered_map<std::string, cir::TIndex> m_named_types;
            std::unordered_map<std::string, cir::TIndex> m_composite_types;
            std::unordered_map<const ast::AST *,
                               std::unordered_map<Node::NIndex, cir::TIndex>>
                m_type_cache;
            std::vector<std::unordered_map<std::string, cir::TIndex>> m_scopes;

            cir::Body *m_current_body = nullptr;
            std::string m_current_path;
        };
    } // namespace

    LowerResult lower(const std::vector<SourceUnit> &units)
    {
        LowerResult result;
        Lowerer lowerer(result);
        lowerer.run(units);
        return result;
    }

} // namespace cora::frontend
