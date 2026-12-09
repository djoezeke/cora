#ifndef CORA_SUPPORT_IMPORTSYNTAX_H
#define CORA_SUPPORT_IMPORTSYNTAX_H

#include <string_view>

namespace cora::support
{

    struct ImportSyntaxResult
    {
        bool valid = false;
    };

    [[nodiscard]] inline ImportSyntaxResult
    parse_import_syntax(std::string_view text) noexcept
    {
        if (text.size() < 3 || text.front() != '"' || text.back() != '"')
        {
            return {};
        }

        text.remove_prefix(1);
        text.remove_suffix(1);
        if (text.empty())
        {
            return {};
        }

        bool in_selection = false;
        bool expect_symbol = false;
        for (char ch : text)
        {
            if (!in_selection)
            {
                if (ch == '{')
                {
                    if (text.find("::{") == std::string_view::npos)
                    {
                        return {};
                    }
                    in_selection = true;
                    expect_symbol = true;
                }
                else if (ch == '}')
                {
                    return {};
                }
                continue;
            }

            if (ch == '{')
            {
                return {};
            }
            if (ch == ',')
            {
                if (expect_symbol)
                {
                    return {};
                }
                expect_symbol = true;
            }
            else if (ch == '}')
            {
                if (expect_symbol)
                {
                    return {};
                }
                in_selection = false;
            }
            else if (ch != ' ' && ch != '\t')
            {
                expect_symbol = false;
            }
        }
        return {!in_selection};
    }

} // namespace cora::support

#endif // CORA_SUPPORT_IMPORTSYNTAX_H
