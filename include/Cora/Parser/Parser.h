#ifndef CORA_PARSE_PARSER_H
#define CORA_PARSE_PARSER_H

#include <Cora/AST/AST.h>
#include <Cora/Core/DiagnosticCodes.h>
#include <Cora/Parser/Config.h>
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace cora::diag
{
class DiagnosticEngine;
}

namespace cora::parser
{

    using namespace cora::core;
    using namespace cora::diag;
    using Token = cora::Token;
    using Tag = Token::Tag;

    class Parser final
    {
    public:
        explicit Parser(ast::AST &ast, Config config = {});

        [[nodiscard]] const ast::AST &parse();
        [[nodiscard]] ast::AST &ast() noexcept { return m_ast; }
        [[nodiscard]] const ast::AST &ast() const noexcept { return m_ast; }

    private:
        void finishRoot();
        void addParsedDecl(ast::Node::NIndex node, std::size_t node_begin,
                           std::size_t extra_begin);

        [[nodiscard]] Token peek(std::size_t lookahead = 0) const;
        [[nodiscard]] Token::Tag peekTag(std::size_t lookahead = 0) const;
        [[nodiscard]] Token advance();
        [[nodiscard]] bool check(Token::Tag tag) const;
        [[nodiscard]] bool match(Token::Tag tag);
        [[nodiscard]] bool expect(Token::Tag tag);
        [[nodiscard]] bool atEnd() const;
        [[nodiscard]] std::size_t cursor() const noexcept { return m_cursor; }
        [[nodiscard]] ast::Node::TIndex currentIndex() const noexcept;
        [[nodiscard]] ast::Node::TIndex previousIndex() const noexcept;
        [[nodiscard]] std::size_t contentTokenCount() const noexcept;
        void markLimitIfNeeded();

        void report(DiagID id, core::SourceSpan span, std::string message,
                    Severity severity = Severity::Error);
        void errorExpected(Token::Tag expected);
        void errorUnexpectedEof();
        void errorUnclosed(Token::Tag delimiter);
        void warnMissingSemicolon();
        [[nodiscard]] core::SourceSpan tokenSpan(
            ast::Node::TIndex index) const;
        [[nodiscard]] core::SourceSpan tokenSpan(const Token &token) const;

        void synchronizeStatement();
        void synchronizeTopLevel();
        void synchronizeMember();

        void parseTopLevelList();
        ast::Node::NIndex parseTopLevelDecl();
        ast::Node::NIndex parseImportDecl();
        ast::Node::NIndex parseStructDecl(bool named);
        ast::Node::NIndex parseTypeDecl();
        ast::Node::NIndex parseFnDecl();
        ast::Node::NIndex parseVarDecl(bool consume_semicolon = true);
        ast::Node::NIndex parseShorthandDecl(bool consume_semicolon = true);
        ast::Node::NIndex parseStatement();
        ast::Node::NIndex parseBlock();
        ast::Node::NIndex parseBody();
        ast::Node::NIndex parseIf();
        ast::Node::NIndex parseWhile();
        ast::Node::NIndex parseFor();
        ast::Node::NIndex parseForInit();
        ast::Node::NIndex parseReturn();
        ast::Node::NIndex parseBreak(bool is_break);
        ast::Node::NIndex parseContinue();
        ast::Node::NIndex parseDefer();
        ast::Node::NIndex parseExpressionStatement();

        ast::Node::NIndex parseFnRest(ast::Node::TIndex start_token,
                                      bool allow_name);
        ast::Node::NIndex parseParam(bool named);
        std::vector<ast::Node::NIndex> parseParamList(bool named);
        void skipGenericParams();
        void skipGenericArgs();
        ast::Node::NIndex parseStructMember();
        [[nodiscard]] bool looksLikeGenericArgs() const;
        [[nodiscard]] bool isIdentifierText(std::size_t index,
                                            std::string_view text) const;

        ast::Node::NIndex parseExpression(int min_precedence = 1,
                                          bool allow_struct_init = true);
        ast::Node::NIndex parseUnary(bool allow_struct_init);
        ast::Node::NIndex parsePostfix(ast::Node::NIndex base,
                                       bool allow_struct_init);
        ast::Node::NIndex parsePrimary(bool allow_struct_init);
        ast::Node::NIndex parseStructInit(ast::Node::NIndex type,
                                          bool allow_struct_init);
        ast::Node::NIndex parseParen();
        ast::Node::NIndex parseArrayInit();
        std::vector<ast::Node::NIndex> parseArguments();

        ast::Node::NIndex parseType();
        ast::Node::NIndex parseTypeFn();

        [[nodiscard]] ast::Node::NIndex makeMalformed();
        [[nodiscard]] ast::Node::NIndex makeNode(
            ast::Node::Tag tag, ast::Node::TIndex main_token,
            const ast::Node::Data &data, ast::Node::TIndex first,
            ast::Node::TIndex last);
        [[nodiscard]] static int precedence(Token::Tag tag) noexcept;
        [[nodiscard]] static bool rightAssociative(Token::Tag tag) noexcept;
        [[nodiscard]] static bool isAssignment(Token::Tag tag) noexcept;
        [[nodiscard]] static bool startsExpression(Token::Tag tag) noexcept;
        [[nodiscard]] static bool startsDeclaration(Token::Tag tag) noexcept;

        ast::AST &m_ast;
        Config m_config;
        std::size_t m_cursor = 0;
        std::size_t m_limit = 0;
        bool m_emitting = true;
        std::vector<ast::Node::NIndex> m_topLevel;
    };

    void reportDiagnostics(const ast::AST &ast,
                           cora::diag::DiagnosticEngine &diagnostics);

} // namespace cora::parser

#endif // CORA_PARSE_PARSER_H
