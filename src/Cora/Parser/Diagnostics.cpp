/**
 * @file Diagnostics.cpp
 * @brief Implements translation of recorded AST parse errors into rich
 *        `DiagnosticEngine` records.
 *
 * Each error keeps its stable diagnostic ID and span; parser-phase errors gain
 * a generic corrective help note. Inactive diagnostics (suppressed by the
 * engine) are skipped without consuming builder state.
 */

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
