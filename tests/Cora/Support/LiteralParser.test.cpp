#include <Cora/Support/LiteralParser.h>

#include <catch2/catch_test_macros.hpp>

#include <string>

using cora::support::LiteralError;
using cora::support::decode_char_literal;
using cora::support::decode_string_literal;
using cora::support::parse_float_literal;
using cora::support::parse_integer_literal;

TEST_CASE("LiteralParser decodes integer bases and separators",
          "[support][literals]")
{
    const auto decimal = parse_integer_literal("1_000_000");
    REQUIRE(decimal.has_value());
    REQUIRE(decimal->value == 1000000);
    REQUIRE(decimal->base == 10);
    REQUIRE(decimal->bit_width == 64);
    REQUIRE(decimal->is_signed);

    const auto hexadecimal = parse_integer_literal("0xFF");
    REQUIRE(hexadecimal.has_value());
    REQUIRE(hexadecimal->value == 255);
    REQUIRE(hexadecimal->base == 16);

    const auto binary = parse_integer_literal("0b1010");
    REQUIRE(binary.has_value());
    REQUIRE(binary->value == 10);
    REQUIRE(binary->base == 2);

    const auto octal = parse_integer_literal("0o755");
    REQUIRE(octal.has_value());
    REQUIRE(octal->value == 493);
    REQUIRE(octal->base == 8);

    const auto negative = parse_integer_literal("-42");
    REQUIRE(negative.has_value());
    REQUIRE(negative->negative);
    REQUIRE(negative->value == 42);
}

TEST_CASE("LiteralParser preserves numeric suffixes", "[support][literals]")
{
    const auto unsigned_suffix = parse_integer_literal("42u8");
    REQUIRE(unsigned_suffix.has_value());
    REQUIRE(unsigned_suffix->has_suffix);
    REQUIRE(unsigned_suffix->suffix == "u8");
    REQUIRE(unsigned_suffix->bit_width == 8);
    REQUIRE_FALSE(unsigned_suffix->is_signed);
    REQUIRE(unsigned_suffix->value == 42);

    const auto signed_suffix = parse_integer_literal("7i32");
    REQUIRE(signed_suffix.has_value());
    REQUIRE(signed_suffix->suffix == "i32");
    REQUIRE(signed_suffix->bit_width == 32);
    REQUIRE(signed_suffix->is_signed);

    const auto floating = parse_float_literal("3.5f32");
    REQUIRE(floating.has_value());
    REQUIRE(floating->has_suffix);
    REQUIRE(floating->suffix == "f32");
    REQUIRE(floating->bit_width == 32);
    REQUIRE(floating->value == 3.5);
}

TEST_CASE("LiteralParser rejects malformed numbers", "[support][literals]")
{
    LiteralError error;
    REQUIRE_FALSE(parse_integer_literal("", &error));
    REQUIRE_FALSE(error.message.empty());

    REQUIRE_FALSE(parse_integer_literal("0xZZ", &error));
    REQUIRE_FALSE(parse_float_literal("not-a-number", &error));
}

TEST_CASE("LiteralParser decodes strings and escapes", "[support][literals]")
{
    const auto plain = decode_string_literal("\"hello\"");
    REQUIRE(plain.has_value());
    REQUIRE(*plain == "hello");

    const auto escapes = decode_string_literal("\"a\\n\\t\\\\\\\"b\"");
    REQUIRE(escapes.has_value());
    REQUIRE(*escapes == "a\n\t\\\"b");

    const auto hex = decode_string_literal("\"\\x41\"");
    REQUIRE(hex.has_value());
    REQUIRE(*hex == "A");

    const auto unicode = decode_string_literal("\"\\u{1F600}\"");
    REQUIRE(unicode.has_value());
    REQUIRE(unicode->size() == 4);
    REQUIRE(static_cast<unsigned char>((*unicode)[0]) == 0xF0);

    REQUIRE_FALSE(decode_string_literal("\"unterminated\""));
}

TEST_CASE("LiteralParser decodes character literals", "[support][literals]")
{
    const auto ascii = decode_char_literal("'A'");
    REQUIRE(ascii.has_value());
    REQUIRE(*ascii == U'A');

    const auto escape = decode_char_literal("'\\n'");
    REQUIRE(escape.has_value());
    REQUIRE(*escape == U'\n');

    const auto unicode = decode_char_literal("'\\u{03B1}'");
    REQUIRE(unicode.has_value());
    REQUIRE(*unicode == U'\u03B1');

    REQUIRE_FALSE(decode_char_literal("''"));
    REQUIRE_FALSE(decode_char_literal("'ab'"));
}
