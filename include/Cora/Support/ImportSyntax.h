/**
 * @file ImportSyntax.h
 * @brief Defines parsing of Cora import specifiers into module paths and
 *        optional selected symbols.
 *
 * The parser is header-only, allocation-light, and purely syntactic. It accepts
 * `"module"` and `"module::{a, b}"` and rejects empty modules, empty selection
 * slots, and stray braces. Duplicate selected names are preserved in source
 * order. The parser never touches the filesystem.
 */
#ifndef CORA_SUPPORT_IMPORTSYNTAX_H
#define CORA_SUPPORT_IMPORTSYNTAX_H

#include <string>
#include <string_view>
#include <vector>

/** @brief Canonical interning and source-oriented support utilities. */
namespace cora::support
{

    /**
     * @brief Result of parsing one import target.
     */
    struct ImportSpec
    {
        bool valid = false; ///< True when the specifier parsed successfully.
        std::string module; ///< Module path without surrounding quotes.
        std::vector<std::string> symbols; ///< Selected symbols; empty means whole module.
    };

    // Parse an import target such as `"calc"` or
    // `"std::io::{cout, cin}"` into a module path and optional selected
    // symbols. The returned module never includes the surrounding quotes.
    /**
     * @brief Parses an import target such as `"calc"` or `"std::io::{a, b}"`.
     *
     * @param[in] text Import target including surrounding quotes.
     * @return Parsed specifier; `valid` is false on malformed input.
     */
    [[nodiscard]] inline ImportSpec parse_import_spec(std::string_view text)
    {
        ImportSpec spec;
        if (text.size() < 3 || text.front() != '"' || text.back() != '"')
        {
            return spec;
        }

        text.remove_prefix(1);
        text.remove_suffix(1);
        if (text.empty())
        {
            return spec;
        }

        const std::size_t selection = text.find("::{");
        if (selection == std::string_view::npos)
        {
            if (text.find('{') != std::string_view::npos ||
                text.find('}') != std::string_view::npos)
            {
                return spec;
            }
            spec.module.assign(text);
            spec.valid = !spec.module.empty();
            return spec;
        }

        spec.module.assign(text.substr(0, selection));
        if (spec.module.empty())
        {
            return spec;
        }

        std::string_view symbols = text.substr(selection + 3);
        if (symbols.empty() || symbols.back() != '}')
        {
            return spec;
        }
        symbols.remove_suffix(1);

        bool expect_symbol = true;
        std::size_t start = 0;
        for (std::size_t index = 0; index <= symbols.size(); ++index)
        {
            const bool at_end = index == symbols.size();
            if (at_end && start >= symbols.size() && index != 0)
            {
                // A trailing comma leaves an empty selected-symbol slot.
                return spec;
            }
            const char ch = at_end ? ',' : symbols[index];
            if (ch == ',')
            {
                std::string_view symbol =
                    symbols.substr(start, index - start);
                while (!symbol.empty() &&
                       (symbol.front() == ' ' || symbol.front() == '\t'))
                {
                    symbol.remove_prefix(1);
                }
                while (!symbol.empty() &&
                       (symbol.back() == ' ' || symbol.back() == '\t'))
                {
                    symbol.remove_suffix(1);
                }
                if (symbol.empty())
                {
                    if (expect_symbol)
                    {
                        return spec;
                    }
                }
                else
                {
                    spec.symbols.emplace_back(symbol);
                    expect_symbol = false;
                }
                start = index + 1;
            }
            else if (ch != ' ' && ch != '\t')
            {
                expect_symbol = false;
            }
        }

        if (expect_symbol)
        {
            return spec;
        }
        spec.valid = true;
        return spec;
    }

    /**
     * @brief Minimal validity result for callers that only need a yes/no.
     */
    struct ImportSyntaxResult
    {
        bool valid = false; ///< True when the specifier parsed successfully.
    };

    /**
     * @brief Checks whether `text` is a syntactically valid import target.
     *
     * @param[in] text Import target including surrounding quotes.
     * @return Validity result.
     */
    [[nodiscard]] inline ImportSyntaxResult
    parse_import_syntax(std::string_view text) noexcept
    {
        return {parse_import_spec(text).valid};
    }

} // namespace cora::support

#endif // CORA_SUPPORT_IMPORTSYNTAX_H
