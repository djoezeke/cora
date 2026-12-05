#ifndef CORA_PARSER_CONFIG_H
#define CORA_PARSER_CONFIG_H

#include <cstddef>

namespace cora::parser
{
    struct Config
    {
        /// Recover from syntax errors and keep parsing instead of stopping at
        /// the first diagnostic.
        bool errorRecovery = true;

        /// Accept expression statements and `name := value` at file scope.
        bool allowTopLevelExpressions = true;

        /// Stop recording new parser errors after this many. 0 means unlimited.
        std::size_t maxErrors = 100;
    };

} // namespace cora::parser

#endif // CORA_PARSER_CONFIG_H
