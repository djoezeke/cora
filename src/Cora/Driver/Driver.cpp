#include <Cora/AST/AST.h>
#include <Cora/CIR/Lowering.h>
#include <Cora/CIR/Printer.h>
#include <Cora/CIR/Verifier.h>
#include <Cora/Driver/Driver.h>
#include <Cora/Lexer/Lexer.h>
#include <Cora/Parser/Parser.h>

#include <fstream>
#include <iterator>
#include <ostream>
#include <sstream>

namespace cora::driver
{

    bool Driver::lower_source(std::string_view source, ast::AST &ast,
                              cir::CIR &cir, std::string &error,
                              std::string_view source_name)
    {
        error.clear();
        ast.clear();
        ast.source.assign(source);
        ast.tokens = lexer::Lexer(ast.source).lex();
        parser::Parser parser(ast);
        (void)parser.parse();

        if (ast.hasErrors())
        {
            std::ostringstream message;
            for (const ast::ParseError &parse_error : ast.errors)
            {
                message << parse_error.message << " at byte "
                        << parse_error.span.start_offset << '\n';
            }
            error = message.str();
            return false;
        }

        try
        {
            cir::Lowerer(ast, cir).lower();
            if (!source_name.empty())
            {
                cir.set_source_file(1, source_name);
            }
        }
        catch (const cir::LoweringError &lowering_error)
        {
            error = lowering_error.what();
            return false;
        }

        if (!cir::Verifier::verify(cir, error))
        {
            return false;
        }
        return true;
    }

    int Driver::run(int argc, char **argv, std::ostream &out,
                    std::ostream &err) const
    {
        if (argc != 2 || argv == nullptr || argv[1] == nullptr)
        {
            err << "usage: cora <source.cora>\n";
            return 2;
        }

        const char *path = argv[1];
        std::ifstream input(path, std::ios::binary);
        if (!input)
        {
            err << "cannot open source file: " << path << '\n';
            return 1;
        }
        const std::string source{std::istreambuf_iterator<char>(input),
                                 std::istreambuf_iterator<char>()};
        if (input.bad())
        {
            err << "failed to read source file: " << path << '\n';
            return 1;
        }

        ast::AST ast;
        cir::CIR cir;
        std::string error;
        if (!lower_source(source, ast, cir, error, path))
        {
            err << error;
            if (error.empty() || error.back() != '\n')
            {
                err << '\n';
            }
            return 1;
        }
        out << "; Lowered " << path << " to " << cir.size()
            << " CIR instructions.\n";
        cir::Printer::print(cir, out);

        return 0;
    }

} // namespace cora::driver
