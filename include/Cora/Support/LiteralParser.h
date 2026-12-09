#ifndef CORA_SUPPORT_LITERALPARSER_H
#define CORA_SUPPORT_LITERALPARSER_H

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace cora::support
{

    struct LiteralError
    {
        std::string message;
        std::size_t offset = 0;
    };

    struct IntegerLiteral
    {
        std::uint64_t value = 0;
        bool negative = false;
        unsigned base = 10;
        unsigned bit_width = 64;
        bool is_signed = true;
        bool has_suffix = false;
        std::string suffix;
    };

    struct FloatLiteral
    {
        double value = 0.0;
        unsigned bit_width = 64;
        bool has_suffix = false;
        std::string suffix;
    };

    // Parse an integer literal with optional base prefix, digit separators,
    // and a target-width suffix such as `u8`, `i32`, `usize`, or `f64`.
    [[nodiscard]] std::optional<IntegerLiteral>
    parse_integer_literal(std::string_view text, LiteralError *error = nullptr);

    [[nodiscard]] std::optional<FloatLiteral>
    parse_float_literal(std::string_view text, LiteralError *error = nullptr);

    // Decode a quoted string/character literal. The surrounding quote is
    // required. Escape processing covers C escapes, octal, hex, and Unicode
    // scalar values, and emits UTF-8.
    [[nodiscard]] std::optional<std::string>
    decode_string_literal(std::string_view text, LiteralError *error = nullptr);

    [[nodiscard]] std::optional<char32_t>
    decode_char_literal(std::string_view text, LiteralError *error = nullptr);

    [[nodiscard]] std::string encode_utf8(char32_t value);

} // namespace cora::support

#endif // CORA_SUPPORT_LITERALPARSER_H
