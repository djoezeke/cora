#include <Cora/AST/AST.h>
#include <Cora/CIR/Lowering.h>
#include <Cora/CIR/Printer.h>
#include <Cora/CIR/Verifier.h>
#include <Cora/CoraVersion.h>
#include <Cora/Lexer/Lexer.h>
#include <Cora/Parser/Parser.h>

#include <catch2/catch_test_macros.hpp>

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>
#include <string>

namespace
{
    /**
     * @brief Reads a whole file as binary text.
     *
     * @param[in] path File to read.
     * @return File contents, or an empty string when opening fails.
     */
    std::string read_file(const std::string &path)
    {
        std::ifstream input(path, std::ios::binary);
        if (!input)
        {
            return {};
        }
        return std::string(std::istreambuf_iterator<char>(input),
                           std::istreambuf_iterator<char>());
    }

    /**
     * @brief Parses and lowers one source file, running the verifier.
     *
     * @param[in] path Source path.
     * @param[out] ast Receives the parsed tree.
     * @param[out] cir Receives the lowered representation.
     * @param[out] error Receives the first failure description.
     * @return True when parsing, lowering, and verification all succeed.
     */
    bool lower_file(const std::string &path, cora::ast::AST &ast,
                    cora::cir::CIR &cir, std::string &error)
    {
        const std::string source = read_file(path);
        if (source.empty())
        {
            error = "cannot read " + path;
            return false;
        }

        ast.source.assign(source);
        ast.tokens = cora::lexer::Lexer(ast.source).lex();
        cora::parser::Parser parser(ast);
        (void)parser.parse();
        if (ast.hasErrors())
        {
            error = ast.errors.front().message;
            return false;
        }

        cora::cir::Lowerer(ast, cir).lower();
        return cora::cir::Verifier::verify(cir, error);
    }

    /**
     * @brief Prints a lowered representation to a string.
     *
     * @param[in] cir Representation to render.
     * @return Textual CIR dump.
     */
    std::string render(const cora::cir::CIR &cir)
    {
        std::ostringstream output;
        cora::cir::Printer::print(cir, output);
        return output.str();
    }

    /**
     * @brief Runs a shell command and captures standard output.
     *
     * @param[in] command Command line.
     * @return Captured output, or an empty string when the pipe fails.
     */
    std::string run_command(const std::string &command)
    {
#ifdef _WIN32
        FILE *pipe = _popen(command.c_str(), "r");
#else
        FILE *pipe = popen(command.c_str(), "r");
#endif
        if (pipe == nullptr)
        {
            return {};
        }

        std::string output;
        char buffer[256];
        while (std::fgets(buffer, sizeof(buffer), pipe) != nullptr)
        {
            output += buffer;
        }

#ifdef _WIN32
        (void)_pclose(pipe);
#else
        (void)pclose(pipe);
#endif
        return output;
    }
} // namespace

TEST_CASE("language examples parse and lower", "[frontend][examples]")
{
    SECTION("calc.cora")
    {
        cora::ast::AST ast;
        cora::cir::CIR cir;
        std::string error;
        const std::string path =
            std::string(CORA_SOURCE_DIR) + "/examples/calc.cora";
        std::error_code filesystem_error;
        if (!std::filesystem::is_regular_file(path, filesystem_error))
        {
            SKIP("example source is not present: " + path);
        }
        const bool lowered = lower_file(path, ast, cir, error);
        INFO(error);
        REQUIRE(lowered);
        REQUIRE(cir.size() > 0);

        const std::string output = render(cir);
        CHECK(output.find("function @\"add\"") != std::string::npos);
        CHECK(output.find("function @\"addi\"") != std::string::npos);
        CHECK(output.find("add ") != std::string::npos);
    }

    SECTION("main.cora")
    {
        cora::ast::AST ast;
        cora::cir::CIR cir;
        std::string error;
        const std::string path =
            std::string(CORA_SOURCE_DIR) + "/examples/main.cora";
        std::error_code filesystem_error;
        if (!std::filesystem::is_regular_file(path, filesystem_error))
        {
            SKIP("example source is not present: " + path);
        }
        const bool lowered = lower_file(path, ast, cir, error);
        INFO(error);
        REQUIRE(lowered);
        REQUIRE(cir.size() > 0);

        const std::string output = render(cir);
        CHECK(output.find("function @\"main\"") != std::string::npos);
        CHECK(output.find("alloca \"sum\"") != std::string::npos);
        CHECK(output.find("alloca \"i\"") != std::string::npos);
        CHECK(output.find("loop [") != std::string::npos);
        CHECK(output.find("condbr ") != std::string::npos);
        CHECK(output.find("symbol @\"add\"") != std::string::npos);
    }
}

#ifdef CORA_EXECUTABLE
TEST_CASE("cora --version reports the build identity", "[cli][version]")
{
    const std::string command =
        std::string("\"") + CORA_EXECUTABLE + "\" --version";
    const std::string output = run_command(command);
    INFO(output);
    CHECK(output.find(cora::CORA_GIT_HASH) != std::string::npos);
    CHECK(output.find(cora::CORA_BUILD_CONFIG) != std::string::npos);
    CHECK(output.find(cora::CORA_FRONTEND_VERSION_HASH) != std::string::npos);
}
#endif
