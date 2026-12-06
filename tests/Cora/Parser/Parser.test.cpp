#include <Cora/Core/DiagnosticEmitter.h>
#include <Cora/Core/DiagnosticEngine.h>
#include <Cora/Lexer/Lexer.h>
#include <Cora/Parser/Parser.h>
#include <Cora/Support/SourceManager.h>
#include <catch2/catch_test_macros.hpp>
#include <cstddef>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>

namespace
{
    using cora::core::FileID;
    using cora::core::SourceManager;
    using cora::parser::Config;
    using cora::parser::Parser;

    std::string read_source_file(const std::string &path)
    {
        std::ifstream file(path, std::ios::binary);
        if (!file.is_open())
        {
            return {};
        }
        std::ostringstream buffer;
        buffer << file.rdbuf();
        return buffer.str();
    }

    struct Fixture
    {
        SourceManager sm;
        cora::ast::AST ast;
        Parser parser;

        Fixture() : parser(ast, Config{}) {}

        const cora::ast::AST &parse(std::string source,
                                    std::string name = "test.cora")
        {
            const FileID id =
                sm.add_virtual_file(std::move(name), std::move(source));
            const auto *file = sm.get_file(id);
            REQUIRE(file != nullptr);
            ast.clear();
            ast.file_id = id;
            ast.source.assign(file->GetContent());
            ast.tokens = cora::lexer::Lexer(ast.source).lex();
            return parser.parse();
        }
    };
} // namespace

TEST_CASE("Parsing syntax fixture produces no errors", "[parser][syntax]")
{
    const std::string path =
        std::string(CORA_SOURCE_DIR) + "/tests/fixtures/syntax.cora";
    const std::string source = read_source_file(path);
    INFO("source path: " << path);
    REQUIRE_FALSE(source.empty());

    Fixture fixture;
    const cora::ast::AST &ast = fixture.parse(source, "syntax.cora");

    std::ostringstream failures;
    for (const auto &error : ast.errors)
    {
        failures << "[" << error.span.start_offset << ','
                 << error.span.end_offset << "] "
                 << cora::diag::diag_info(error.id).code << ": "
                 << error.message << '\n';
    }
    INFO("parser errors:\n"
         << failures.str());
    INFO("nodes: " << ast.nodes.size() << " decls: " << ast.decls.size());
    REQUIRE(ast.errors.empty());
}

TEST_CASE("Leading import declaration is retained in the AST root",
          "[parser][import]")
{
    Fixture fixture;
    const cora::ast::AST &ast = fixture.parse(
        "import \"calc\";\n\npub func main() -> u32 { return 0; }\n",
        "main.cora");
    REQUIRE(ast.errors.empty());
    REQUIRE(ast.root != cora::ast::Node::NNull);

    const auto &root = ast.data(ast.root);
    const cora::ast::IndexList declarations =
        ast.extra(root.extra_data.at, root.extra_data.count);
    REQUIRE(declarations.count == 2);
    REQUIRE(ast.tag(declarations[0]) == cora::ast::Node::Tag::ImportDecl);
    REQUIRE(ast.tag(declarations[1]) == cora::ast::Node::Tag::FnDecl);
    REQUIRE(ast.tokenText(ast.mainToken(declarations[0])) == "\"calc\"");
}

TEST_CASE("Quoted import paths may select symbols from a module",
          "[parser][import]")
{
    Fixture fixture;
    const cora::ast::AST &ast = fixture.parse(
        "import \"std::io::{cout, cin}\";\n"
        "pub func main() -> u32 { return 0; }\n",
        "main.cora");
    REQUIRE(ast.errors.empty());
    const auto &root = ast.data(ast.root);
    const cora::ast::IndexList declarations =
        ast.extra(root.extra_data.at, root.extra_data.count);
    REQUIRE(declarations.count == 2);
    REQUIRE(ast.tag(declarations[0]) == cora::ast::Node::Tag::ImportDecl);
}

TEST_CASE("Malformed selected import lists are rejected",
          "[parser][import]")
{
    Fixture fixture;
    const cora::ast::AST &ast =
        fixture.parse("import \"std::io::{cout,}\";\n", "main.cora");
    REQUIRE_FALSE(ast.errors.empty());
    REQUIRE(ast.errors.front().message.find("invalid import") !=
            std::string::npos);
}

TEST_CASE("Documentation tokens are retained without confusing the parser",
          "[parser][docs]")
{
    Fixture fixture;
    const cora::ast::AST &ast = fixture.parse(
        "/// the entry point\npub func main() -> u32 { return 0; }\n",
        "docs.cora");

    REQUIRE(ast.errors.empty());
    REQUIRE(ast.tokens.tag(0) == cora::Token::Tag::T_DOC_COMMENT);
    REQUIRE(ast.tag(ast.decls.front().node) == cora::ast::Node::Tag::FnDecl);
}

TEST_CASE("Lexer failures produce parser errors and malformed AST nodes",
          "[parser][recovery]")
{
    Fixture fixture;
    const cora::ast::AST &ast =
        fixture.parse("@\npub func main() -> u32 { return 0; }\n", "bad.cora");

    REQUIRE_FALSE(ast.errors.empty());
    bool has_malformed_node = false;
    for (std::size_t index = 0; index < ast.nodeCount(); ++index)
    {
        has_malformed_node |=
            ast.tag(static_cast<cora::ast::Node::NIndex>(index)) ==
            cora::ast::Node::Tag::Malformed;
    }
    REQUIRE(has_malformed_node);
}

TEST_CASE("Lexer and parser errors use the diagnostic engine",
          "[parser][diagnostics]")
{
    SourceManager sources;
    const FileID id = sources.add_virtual_file(
        "diagnostics.cora", "@\npub func main( {\n");
    const auto *file = sources.get_file(id);
    REQUIRE(file != nullptr);

    cora::ast::AST ast;
    ast.file_id = id;
    ast.source.assign(file->GetContent());
    ast.tokens = cora::lexer::Lexer(ast.source).lex();
    Parser parser(ast);
    (void)parser.parse();

    std::ostringstream output;
    cora::diag::DiagnosticEngine diagnostics;
    diagnostics.add_output(cora::diag::DiagnosticFormat::Terminal, sources,
                           output);
    cora::parser::reportDiagnostics(ast, diagnostics);
    diagnostics.finish();

    INFO(output.str());
    REQUIRE(diagnostics.error_count() >= 2);
    const std::string rendered = output.str();
    const std::size_t lexer_error =
        rendered.find("invalid token: unknown character [E1005]");
    REQUIRE(lexer_error != std::string::npos);
    REQUIRE(output.str().find("[E2001]") != std::string::npos);
    REQUIRE(output.str().find("Correct the syntax at the highlighted "
                              "location") != std::string::npos);
    const std::size_t following_parser_error =
        rendered.find("diagnostics.cora:2:16", lexer_error);
    REQUIRE(following_parser_error != std::string::npos);
    REQUIRE(rendered.substr(lexer_error,
                            following_parser_error - lexer_error)
                .find("Correct the syntax") == std::string::npos);
}

TEST_CASE("Parser repairs delimiters and continues after syntax errors",
          "[parser][recovery]")
{
    Fixture fixture;
    const cora::ast::AST &ast = fixture.parse(
        "pub func inserted() -> u32 { return (1; }\n"
        "pub func deleted() -> u32 { return (2 3); }\n"
        "pub func replaced() -> u32 { return (4]; }\n"
        "pub func later() -> u32 { return 5; }\n",
        "recovery.cora");

    REQUIRE(ast.decls.size() == 4);
    REQUIRE(ast.errors.size() == 3);
}

TEST_CASE("Lexer errors render specific diagnostics with colored snippets",
          "[parser][diagnostics][lexer]")
{
    struct LexerFailure
    {
        std::string source;
        cora::diag::DiagID id;
        std::string_view code;
        std::string_view message;
    };

    const LexerFailure failures[] = {
        {"let value := \"broken\n", cora::diag::DiagID::err_unterminated_string,
         "E1001", "unterminated string literal"},
        {"let value := 'x\n", cora::diag::DiagID::err_unterminated_char,
         "E1002", "unterminated character literal"},
        {"/* broken", cora::diag::DiagID::err_unterminated_comment,
         "E1006", "unterminated block comment"},
    };

    Fixture fixture;
    std::ostringstream rendered;
    for (std::size_t index = 0; index < std::size(failures); ++index)
    {
        const LexerFailure &failure = failures[index];
        const cora::ast::AST &ast = fixture.parse(
            failure.source, "lexer-error-" + std::to_string(index) + ".cora");
        REQUIRE(ast.errors.size() == 1);
        REQUIRE(ast.errors.front().id == failure.id);

        cora::diag::DiagnosticEngine diagnostics;
        diagnostics.add_output(cora::diag::DiagnosticFormat::Terminal,
                               fixture.sm, rendered);
        cora::parser::reportDiagnostics(ast, diagnostics);
        diagnostics.finish();
    }

    const std::string output = rendered.str();
    for (const LexerFailure &failure : failures)
    {
        REQUIRE(output.find(failure.code) != std::string::npos);
        REQUIRE(output.find(failure.message) != std::string::npos);
    }
    REQUIRE(output.find("let value := \"broken") != std::string::npos);
    REQUIRE(output.find("let value := 'x") != std::string::npos);
    REQUIRE(output.find("/* broken") != std::string::npos);
    REQUIRE(output.find("\033[1;31m") != std::string::npos);
    REQUIRE(output.find("\033[0m") != std::string::npos);
}
