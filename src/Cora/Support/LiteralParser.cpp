/**
 * @file LiteralParser.cpp
 * @brief Implements integer/float decoding, escape processing, UTF-8
 *        validation, and quoted literal decoding.
 *
 * Helpers report failures through an optional `LiteralError` and never throw.
 * Numeric parsing checks overflow before each multiply/add, and escapes reject
 * surrogates and values above `U+10FFFF` rather than truncating them.
 */

#include <Cora/Support/LiteralParser.h>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <limits>
#include <system_error>
#include <vector>

namespace cora::support
{
    namespace
    {
        /**
         * @brief Stores a failure message when an error sink is supplied.
         *
         * @param[out] error Optional error sink.
         * @param[in] message Failure reason.
         * @param[in] offset Byte offset where decoding failed.
         */
        void set_error(LiteralError *error, std::string message,
                       std::size_t offset = 0)
        {
            if (error != nullptr)
            {
                error->message = std::move(message);
                error->offset = offset;
            }
        }

        /**
         * @brief Returns true for an ASCII decimal digit.
         *
         * @param[in] ch Character to test.
         * @return True for `0`-`9`.
         */
        [[nodiscard]] bool is_digit(char ch) noexcept
        {
            return ch >= '0' && ch <= '9';
        }

        /**
         * @brief Returns the numeric value of one hexadecimal digit.
         *
         * @param[in] ch Character to decode.
         * @return Value in `[0, 15]`, or `-1` when not a hex digit.
         */
        [[nodiscard]] int hex_value(char ch) noexcept
        {
            if (ch >= '0' && ch <= '9')
            {
                return ch - '0';
            }
            if (ch >= 'a' && ch <= 'f')
            {
                return ch - 'a' + 10;
            }
            if (ch >= 'A' && ch <= 'F')
            {
                return ch - 'A' + 10;
            }
            return -1;
        }

        /**
         * @brief Removes every `_` digit separator.
         *
         * @param[in] text Numeric text.
         * @return Text without separators.
         */
        [[nodiscard]] std::string remove_separators(std::string_view text)
        {
            std::string result;
            result.reserve(text.size());
            for (char ch : text)
            {
                if (ch != '_')
                {
                    result.push_back(ch);
                }
            }
            return result;
        }

        /**
         * @brief One recognized numeric type suffix.
         */
        struct Suffix
        {
            std::string_view text; ///< Suffix spelling such as `u8`.
            unsigned bit_width;    ///< Target width in bits.
            bool is_signed;        ///< Signedness of the target type.
            bool floating;         ///< True for `f32`/`f64`.
        };

        /**
         * @brief Matches a known numeric suffix at the end of `text`.
         *
         * Hexadecimal integers whose trailing digits resemble `f32`/`f64` are
         * not reinterpreted when `allow_float` is false.
         *
         * @param[in] text Literal text.
         * @param[out] body Literal text with the suffix removed.
         * @param[in] allow_float True to consider floating-point suffixes.
         * @return Matched suffix, or null when none applies.
         */
        [[nodiscard]] const Suffix *match_suffix(std::string_view text,
                                                 std::string_view &body,
                                                 bool allow_float) noexcept
        {
            static constexpr Suffix suffixes[] = {
                {"isize", 64, true, false},  {"usize", 64, false, false},
                {"i128", 128, true, false},  {"u128", 128, false, false},
                {"i64", 64, true, false},    {"u64", 64, false, false},
                {"i32", 32, true, false},    {"u32", 32, false, false},
                {"i16", 16, true, false},    {"u16", 16, false, false},
                {"i8", 8, true, false},      {"u8", 8, false, false},
                {"f64", 64, true, true},     {"f32", 32, true, true},
            };

            for (const Suffix &suffix : suffixes)
            {
                if (!allow_float && suffix.floating)
                {
                    continue;
                }
                if (text.size() <= suffix.text.size() ||
                    !text.ends_with(suffix.text))
                {
                    continue;
                }
                const std::string_view candidate =
                    text.substr(0, text.size() - suffix.text.size());
                if (candidate.empty())
                {
                    continue;
                }
                // A hexadecimal integer may end in hex digits that look like
                // an `f32`/`f64` suffix. Do not reinterpret those digits.
                if (suffix.floating &&
                    (candidate.starts_with("0x") ||
                     candidate.starts_with("0X")))
                {
                    continue;
                }
                body = candidate;
                return &suffix;
            }
            return nullptr;
        }

        /**
         * @brief Parses digits in `base` with overflow checking.
         *
         * @param[in] text Digits only; separators must already be removed.
         * @param[in] base Numeric base in `[2, 16]`.
         * @param[out] value Parsed value on success.
         * @return True when every character is a valid digit and no overflow
         *         occurs.
         */
        [[nodiscard]] bool parse_unsigned_digits(std::string_view text,
                                                 unsigned base,
                                                 std::uint64_t &value) noexcept
        {
            if (text.empty())
            {
                return false;
            }
            value = 0;
            for (char ch : text)
            {
                const int digit = hex_value(ch);
                if (digit < 0 || static_cast<unsigned>(digit) >= base)
                {
                    return false;
                }
                if (value >
                    (std::numeric_limits<std::uint64_t>::max() -
                     static_cast<std::uint64_t>(digit)) /
                        base)
                {
                    return false;
                }
                value = value * base + static_cast<std::uint64_t>(digit);
            }
            return true;
        }

        /**
         * @brief Decodes one UTF-8 scalar at `index`.
         *
         * Rejects overlong forms, surrogates, values above `U+10FFFF`,
         * truncated sequences, and invalid continuation bytes.
         *
         * @param[in] text Source bytes.
         * @param[in] index Offset of the first sequence byte.
         * @param[out] value Decoded scalar on success.
         * @param[out] length Encoded byte length on success.
         * @return True when a valid scalar was decoded.
         */
        [[nodiscard]] bool decode_utf8(std::string_view text, std::size_t index,
                                       char32_t &value,
                                       std::size_t &length) noexcept
        {
            if (index >= text.size())
            {
                return false;
            }
            const unsigned char first =
                static_cast<unsigned char>(text[index]);
            if (first < 0x80)
            {
                value = first;
                length = 1;
                return true;
            }
            unsigned count = 0;
            char32_t result = 0;
            if ((first & 0xE0) == 0xC0)
            {
                count = 2;
                result = first & 0x1F;
            }
            else if ((first & 0xF0) == 0xE0)
            {
                count = 3;
                result = first & 0x0F;
            }
            else if ((first & 0xF8) == 0xF0)
            {
                count = 4;
                result = first & 0x07;
            }
            else
            {
                return false;
            }
            if (index + count > text.size())
            {
                return false;
            }
            for (unsigned offset = 1; offset < count; ++offset)
            {
                const unsigned char next =
                    static_cast<unsigned char>(text[index + offset]);
                if ((next & 0xC0) != 0x80)
                {
                    return false;
                }
                result = (result << 6) | (next & 0x3F);
            }
            if ((count == 2 && result < 0x80) ||
                (count == 3 && result < 0x800) ||
                (count == 4 && result < 0x10000) || result > 0x10FFFF ||
                (result >= 0xD800 && result <= 0xDFFF))
            {
                return false;
            }
            value = result;
            length = count;
            return true;
        }

        /**
         * @brief Decodes one backslash escape starting at `index`.
         *
         * Supports C short escapes, one to three octal digits, `\xNN`,
         * `\uXXXX`, `\UXXXXXXXX`, and `\u{...}`.
         *
         * @param[in] text Quoted-literal text.
         * @param[in,out] index Offset of the backslash; advanced past the
         *        consumed escape on success.
         * @param[out] value Decoded scalar on success.
         * @return True when the escape is complete and in range.
         */
        [[nodiscard]] bool parse_escape(std::string_view text, std::size_t &index,
                                        char32_t &value)
        {
            if (index >= text.size() || text[index] != '\\')
            {
                return false;
            }
            ++index;
            if (index >= text.size())
            {
                return false;
            }
            const char escape = text[index++];
            switch (escape)
            {
            case 'a':
                value = 0x07;
                return true;
            case 'b':
                value = 0x08;
                return true;
            case 'f':
                value = 0x0C;
                return true;
            case 'n':
                value = 0x0A;
                return true;
            case 'r':
                value = 0x0D;
                return true;
            case 't':
                value = 0x09;
                return true;
            case 'v':
                value = 0x0B;
                return true;
            case '\\':
            case '\'':
            case '"':
            case '?':
                value = static_cast<unsigned char>(escape);
                return true;
            case '0':
            case '1':
            case '2':
            case '3':
            case '4':
            case '5':
            case '6':
            case '7':
            {
                unsigned result = static_cast<unsigned>(escape - '0');
                for (unsigned count = 1; count < 3 && index < text.size() &&
                                         text[index] >= '0' &&
                                         text[index] <= '7';
                     ++count)
                {
                    result = result * 8 +
                             static_cast<unsigned>(text[index] - '0');
                    ++index;
                }
                value = result;
                return true;
            }
            case 'x':
            {
                unsigned result = 0;
                unsigned count = 0;
                while (count < 2 && index < text.size())
                {
                    const int digit = hex_value(text[index]);
                    if (digit < 0)
                    {
                        break;
                    }
                    result = result * 16 + static_cast<unsigned>(digit);
                    ++index;
                    ++count;
                }
                if (count == 0)
                {
                    return false;
                }
                value = result;
                return true;
            }
            case 'u':
            case 'U':
            {
                unsigned count = escape == 'u' ? 4 : 8;
                if (escape == 'u' && index < text.size() && text[index] == '{')
                {
                    ++index;
                    char32_t result = 0;
                    unsigned digits = 0;
                    while (index < text.size() && text[index] != '}')
                    {
                        const int digit = hex_value(text[index]);
                        if (digit < 0 || digits >= 8)
                        {
                            return false;
                        }
                        result = (result << 4) |
                                 static_cast<char32_t>(digit);
                        ++index;
                        ++digits;
                    }
                    if (index >= text.size() || text[index] != '}' ||
                        digits == 0 || result > 0x10FFFF ||
                        (result >= 0xD800 && result <= 0xDFFF))
                    {
                        return false;
                    }
                    ++index;
                    value = result;
                    return true;
                }
                char32_t result = 0;
                for (unsigned digit_index = 0; digit_index < count;
                     ++digit_index)
                {
                    if (index >= text.size())
                    {
                        return false;
                    }
                    const int digit = hex_value(text[index]);
                    if (digit < 0)
                    {
                        return false;
                    }
                    result = (result << 4) | static_cast<char32_t>(digit);
                    ++index;
                }
                if (result > 0x10FFFF ||
                    (result >= 0xD800 && result <= 0xDFFF))
                {
                    return false;
                }
                value = result;
                return true;
            }
            default:
                return false;
            }
        }

        /**
         * @brief Decodes the body of a quoted string or character literal.
         *
         * @param[in] text Literal text including both quotes.
         * @param[in] quote Required opening/closing quote character.
         * @param[out] error Optional failure details.
         * @return Decoded scalars, or `std::nullopt` on a malformed literal.
         */
        [[nodiscard]] std::optional<std::vector<char32_t>>
        decode_quoted(std::string_view text, char quote, LiteralError *error)
        {
            if (text.size() < 2 || text.front() != quote ||
                text.back() != quote)
            {
                set_error(error, "malformed quoted literal");
                return std::nullopt;
            }

            std::vector<char32_t> values;
            for (std::size_t index = 1; index + 1 < text.size();)
            {
                if (text[index] == '\\')
                {
                    char32_t value = 0;
                    if (!parse_escape(text, index, value))
                    {
                        set_error(error, "invalid escape sequence", index);
                        return std::nullopt;
                    }
                    values.push_back(value);
                    continue;
                }

                char32_t value = 0;
                std::size_t length = 0;
                if (!decode_utf8(text, index, value, length))
                {
                    set_error(error, "invalid UTF-8 in literal", index);
                    return std::nullopt;
                }
                values.push_back(value);
                index += length;
            }
            return values;
        }
    } // namespace

    std::optional<IntegerLiteral>
    parse_integer_literal(std::string_view text, LiteralError *error)
    {
        text = std::string_view(text.data(), text.size());
        if (text.empty())
        {
            set_error(error, "empty integer literal");
            return std::nullopt;
        }

        IntegerLiteral result;
        if (text.front() == '+' || text.front() == '-')
        {
            result.negative = text.front() == '-';
            text.remove_prefix(1);
        }

        std::string_view body = text;
        const Suffix *suffix = match_suffix(text, body, false);
        if (suffix != nullptr)
        {
            result.has_suffix = true;
            result.suffix.assign(suffix->text);
            result.bit_width = suffix->bit_width;
            result.is_signed = suffix->is_signed;
        }

        const std::string cleaned = remove_separators(body);
        std::string_view digits = cleaned;
        if (digits.size() >= 2 && digits[0] == '0')
        {
            switch (digits[1])
            {
            case 'x':
            case 'X':
                result.base = 16;
                digits.remove_prefix(2);
                break;
            case 'b':
            case 'B':
                result.base = 2;
                digits.remove_prefix(2);
                break;
            case 'o':
            case 'O':
                result.base = 8;
                digits.remove_prefix(2);
                break;
            default:
                break;
            }
        }

        if (digits.empty() ||
            !parse_unsigned_digits(digits, result.base, result.value))
        {
            set_error(error, "invalid or overflowing integer literal");
            return std::nullopt;
        }
        if (result.negative &&
            result.value > static_cast<std::uint64_t>(
                               std::numeric_limits<std::int64_t>::max()) +
                               1)
        {
            set_error(error, "integer literal is out of range");
            return std::nullopt;
        }
        return result;
    }

    std::optional<FloatLiteral>
    parse_float_literal(std::string_view text, LiteralError *error)
    {
        if (text.empty())
        {
            set_error(error, "empty floating-point literal");
            return std::nullopt;
        }

        FloatLiteral result;
        std::string_view body = text;
        const Suffix *suffix = match_suffix(text, body, true);
        if (suffix != nullptr && suffix->floating)
        {
            result.has_suffix = true;
            result.suffix.assign(suffix->text);
            result.bit_width = suffix->bit_width;
        }

        const std::string cleaned = remove_separators(body);
        double value = 0.0;
        if (cleaned.size() > 2 && cleaned[0] == '0' &&
            (cleaned[1] == 'x' || cleaned[1] == 'X'))
        {
            const auto parsed = std::from_chars(
                cleaned.data() + 2, cleaned.data() + cleaned.size(), value,
                std::chars_format::hex);
            if (parsed.ec != std::errc{} ||
                parsed.ptr != cleaned.data() + cleaned.size())
            {
                set_error(error, "invalid hexadecimal floating-point literal");
                return std::nullopt;
            }
        }
        else
        {
            const auto parsed = std::from_chars(
                cleaned.data(), cleaned.data() + cleaned.size(), value,
                std::chars_format::general);
            if (parsed.ec != std::errc{} ||
                parsed.ptr != cleaned.data() + cleaned.size())
            {
                set_error(error, "invalid floating-point literal");
                return std::nullopt;
            }
        }
        result.value = value;
        return result;
    }

    std::optional<std::string>
    decode_string_literal(std::string_view text, LiteralError *error)
    {
        const auto values = decode_quoted(text, '"', error);
        if (!values)
        {
            return std::nullopt;
        }
        std::string result;
        for (char32_t value : *values)
        {
            result.append(encode_utf8(value));
        }
        return result;
    }

    std::optional<char32_t>
    decode_char_literal(std::string_view text, LiteralError *error)
    {
        const auto values = decode_quoted(text, '\'', error);
        if (!values)
        {
            return std::nullopt;
        }
        if (values->size() != 1)
        {
            set_error(error, "character literal must contain one scalar value");
            return std::nullopt;
        }
        return values->front();
    }

    std::string encode_utf8(char32_t value)
    {
        std::string result;
        if (value <= 0x7F)
        {
            result.push_back(static_cast<char>(value));
        }
        else if (value <= 0x7FF)
        {
            result.push_back(static_cast<char>(0xC0 | (value >> 6)));
            result.push_back(static_cast<char>(0x80 | (value & 0x3F)));
        }
        else if (value <= 0xFFFF)
        {
            result.push_back(static_cast<char>(0xE0 | (value >> 12)));
            result.push_back(static_cast<char>(0x80 | ((value >> 6) & 0x3F)));
            result.push_back(static_cast<char>(0x80 | (value & 0x3F)));
        }
        else
        {
            result.push_back(static_cast<char>(0xF0 | (value >> 18)));
            result.push_back(static_cast<char>(0x80 | ((value >> 12) & 0x3F)));
            result.push_back(static_cast<char>(0x80 | ((value >> 6) & 0x3F)));
            result.push_back(static_cast<char>(0x80 | (value & 0x3F)));
        }
        return result;
    }

} // namespace cora::support
