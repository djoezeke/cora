#include <Cora/Core/DiagnosticEngine.h>
#include <Cora/Parser/Parser.h>

namespace cora::parser
{

    void reportDiagnostics(const ast::AST &ast,
                           cora::diag::DiagnosticEngine &diagnostics)
    {
        for (const ast::ParseError &error : ast.errors)
        {
            cora::diag::DiagnosticBuilder builder =
                diagnostics.diag(error.id, error.span);
            if (!builder.active())
            {
                continue;
            }

            builder.message(error.message);
            if (cora::diag::diag_info(error.id).phase ==
                cora::diag::DiagPhase::Parser)
            {
                builder.help("Correct the syntax at the highlighted location "
                             "and add or change the expected token.");
            }
        }
    }

} // namespace cora::parser
