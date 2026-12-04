#ifndef CORA_LEXER_DIAGNOSTICS_H
#define CORA_LEXER_DIAGNOSTICS_H

#include <cora/Diag/Diagnostic.h>


namespace cora {

    namespace diag {
        enum {
            #define DIAG(ENUM, ...) ENUM,
            #include <cora/Lexer/Diagnostics.inc">
            #undef DIAG
            NUM_DIAGNOSTICS
        };
} // namespace diag

} // namespace cora

#endif // CORA_LEXER_DIAGNOSTICS_H
