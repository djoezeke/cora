#ifndef CORA_SUPPORT_IMPORTSYNTAX_H
#define CORA_SUPPORT_IMPORTSYNTAX_H

#include <cctype>
#include <string>
#include <string_view>
#include <vector>

namespace cora::support
{
    struct ImportSyntax
    {
        std::string module;
        std::vector<std::string> symbols;
        bool valid = false;
    };

    [[nodiscard]] inline ImportSyntax parse_import_syntax(std::string_view text)
    {
        ImportSyntax result;
        if (text.size() >= 2 &&
            ((text.front() == '"' && text.back() == '"') ||
             (text.front() == '\'' && text.back() == '\'')))
        {
            text.remove_prefix(1);
            text.remove_suffix(1);
        }

        const std::size_t selector_start = text.rfind("::{");
        if (selector_start == std::string_view::npos)
        {
            result.module.assign(text);
            result.valid = !result.module.empty();
            return result;
        }

        if (selector_start == 0 || text.back() != '}')
            return result;

        result.module.assign(text.substr(0, selector_start));
        std::string_view selectors =
            text.substr(selector_start + 3, text.size() - selector_start - 4);
        while (!selectors.empty())
        {
            const std::size_t comma = selectors.find(',');
            std::string_view symbol = selectors.substr(0, comma);
            while (!symbol.empty() &&
                   std::isspace(static_cast<unsigned char>(symbol.front())))
                symbol.remove_prefix(1);
            while (!symbol.empty() &&
                   std::isspace(static_cast<unsigned char>(symbol.back())))
                symbol.remove_suffix(1);
            if (symbol.empty())
                return result;
            for (const unsigned char character : symbol)
            {
                if (!(std::isalnum(character) || character == '_' ||
                      character >= 0x80))
                    return result;
            }
            result.symbols.emplace_back(symbol);
            if (comma == std::string_view::npos)
                break;
            selectors.remove_prefix(comma + 1);
            if (selectors.empty())
                return result;
        }

        result.valid = !result.module.empty() && !result.symbols.empty();
        return result;
    }
} // namespace cora::support

#endif // CORA_SUPPORT_IMPORTSYNTAX_H
