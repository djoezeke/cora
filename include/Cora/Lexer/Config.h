#ifndef CORA_LEXER_CONFIG_H
#define CORA_LEXER_CONFIG_H

namespace cora::lexer
{
    struct Config
    {
        /// Recognize and skip `//` and `/* ... */` comments.
        bool enableComments = true;
    };

} // namespace cora::lexer

#endif // CORA_LEXER_CONFIG_H
