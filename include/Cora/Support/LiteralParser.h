/**
 * @file LiteralParser.h
 * @brief Declares decoding of integer, float, string, and character literals
 *        into host values with optional error details.
 *
 * Every parser returns `std::nullopt` on failure and, when `error` is
 * non-null, fills it with a message and a byte offset into the supplied text.
 * Successful results retain suffix information so lowering can pick an exact
 * CIR type.
 */
#ifndef CORA_SUPPORT_LITERALPARSER_H
#define CORA_SUPPORT_LITERALPARSER_H

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

/** @brief Canonical interning and source-oriented support utilities. */
namespace cora::support
{

    /**
     * @brief Failure details from a literal parser.
     */
    struct LiteralError
    {
        std::string message; ///< Human-readable failure reason.
        std::size_t offset = 0; ///< Byte offset in the input where decoding failed.
    };

    /**
     * @brief Decoded integer literal and its target type information.
     */
    struct IntegerLiteral
    {
        std::uint64_t value = 0; ///< Magnitude; sign is stored separately.
        bool negative = false; ///< True when the literal was negated.
        unsigned base = 10; ///< Numeric base (2, 8, 10, or 16).
        unsigned bit_width = 64; ///< Target width selected by suffix or default.
        bool is_signed = true; ///< True for signed target types.
        bool has_suffix = false; ///< True when a type suffix was present.
        std::string suffix; ///< Suffix text such as `u8` or `i32`.
    };

    /**
     * @brief Decoded floating-point literal and its target type information.
     */
    struct FloatLiteral
    {
        double value = 0.0; ///< Decoded value.
        unsigned bit_width = 64; ///< Target width selected by suffix or default.
        bool has_suffix = false; ///< True when a type suffix was present.
        std::string suffix; ///< Suffix text such as `f32`.
    };

    // Parse an integer literal with optional base prefix, digit separators,
    // and a target-width suffix such as `u8`, `i32`, `usize`, or `f64`.
    /**
     * @brief Parses an integer literal.
     *
     * @param[in] text Literal text, optionally signed and suffixed.
     * @param[out] error Optional failure details.
     * @return Decoded literal, or `std::nullopt` on malformed input/overflow.
     */
    [[nodiscard]] std::optional<IntegerLiteral>
    parse_integer_literal(std::string_view text, LiteralError *error = nullptr);

    /**
     * @brief Parses a floating-point literal.
     *
     * @param[in] text Literal text, optionally signed and suffixed.
     * @param[out] error Optional failure details.
     * @return Decoded literal, or `std::nullopt` on malformed input.
     */
    [[nodiscard]] std::optional<FloatLiteral>
    parse_float_literal(std::string_view text, LiteralError *error = nullptr);

    // Decode a quoted string/character literal. The surrounding quote is
    // required. Escape processing covers C escapes, octal, hex, and Unicode
    // scalar values, and emits UTF-8.
    /**
     * @brief Decodes a quoted string literal into UTF-8 bytes.
     *
     * @param[in] text Literal text including surrounding quotes.
     * @param[out] error Optional failure details.
     * @return Decoded bytes, or `std::nullopt` on a malformed escape or quote.
     */
    [[nodiscard]] std::optional<std::string>
    decode_string_literal(std::string_view text, LiteralError *error = nullptr);

    /**
     * @brief Decodes a quoted character literal.
     *
     * @param[in] text Literal text including surrounding quotes.
     * @param[out] error Optional failure details.
     * @return Unicode scalar value, or `std::nullopt` when not exactly one
     *         scalar.
     */
    [[nodiscard]] std::optional<char32_t>
    decode_char_literal(std::string_view text, LiteralError *error = nullptr);

    /**
     * @brief Encodes a code point as UTF-8.
     *
     * The function does not validate `value`: surrogates and values above
     * `U+10FFFF` are encoded as-is, so callers must reject them first.
     *
     * @param[in] value Code point to encode.
     * @return UTF-8 byte sequence (one to four bytes).
     */
    [[nodiscard]] std::string encode_utf8(char32_t value);

} // namespace cora::support

#endif // CORA_SUPPORT_LITERALPARSER_H
