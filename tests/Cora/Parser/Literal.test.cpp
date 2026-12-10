#include <Cora/Parser/Parser.h>

#include <catch2/catch_test_macros.hpp>

#include <string>

using cora::parser::LiteralError;
using cora::parser::decodeCharLiteral;
using cora::parser::decodeStringLiteral;
using cora::parser::parseFloatLiteral;
using cora::parser::parseIntegerLiteral;

TEST_CASE("Parser decodes integer bases and separators",
          "[parser][literals]")
{
    const auto decimal = parseIntegerLiteral("1_000_000");
    REQUIRE(decimal.has_value());
    REQUIRE(decimal->value == 1000000);
    REQUIRE(decimal->base == 10);
    REQUIRE(decimal->bit_width == 64);
    REQUIRE(decimal->is_signed);

    const auto hexadecimal = parseIntegerLiteral("0xFF");
    REQUIRE(hexadecimal.has_value());
    REQUIRE(hexadecimal->value == 255);
    REQUIRE(hexadecimal->base == 16);

    const auto binary = parseIntegerLiteral("0b1010");
    REQUIRE(binary.has_value());
    REQUIRE(binary->value == 10);
    REQUIRE(binary->base == 2);

    const auto octal = parseIntegerLiteral("0o755");
    REQUIRE(octal.has_value());
    REQUIRE(octal->value == 493);
    REQUIRE(octal->base == 8);

    const auto negative = parseIntegerLiteral("-42");
    REQUIRE(negative.has_value());
    REQUIRE(negative->negative);
    REQUIRE(negative->value == 42);
}

TEST_CASE("Parser preserves numeric suffixes", "[parser][literals]")
{
    const auto unsigned_suffix = parseIntegerLiteral("42u8");
    REQUIRE(unsigned_suffix.has_value());
    REQUIRE(unsigned_suffix->has_suffix);
    REQUIRE(unsigned_suffix->suffix == "u8");
    REQUIRE(unsigned_suffix->bit_width == 8);
    REQUIRE_FALSE(unsigned_suffix->is_signed);
    REQUIRE(unsigned_suffix->value == 42);

    const auto signed_suffix = parseIntegerLiteral("7i32");
    REQUIRE(signed_suffix.has_value());
    REQUIRE(signed_suffix->suffix == "i32");
    REQUIRE(signed_suffix->bit_width == 32);
    REQUIRE(signed_suffix->is_signed);

    const auto floating = parseFloatLiteral("3.5f32");
    REQUIRE(floating.has_value());
    REQUIRE(floating->has_suffix);
    REQUIRE(floating->suffix == "f32");
    REQUIRE(floating->bit_width == 32);
    REQUIRE(floating->value == 3.5);
}

TEST_CASE("Parser rejects malformed numbers", "[parser][literals]")
{
    LiteralError error;
    REQUIRE_FALSE(parseIntegerLiteral("", &error));
    REQUIRE_FALSE(error.message.empty());

    REQUIRE_FALSE(parseIntegerLiteral("0xZZ", &error));
    REQUIRE_FALSE(parseFloatLiteral("not-a-number", &error));
}

TEST_CASE("Parser decodes strings and escapes", "[parser][literals]")
{
    const auto plain = decodeStringLiteral("\"hello\"");
    REQUIRE(plain.has_value());
    REQUIRE(*plain == "hello");

    const auto escapes = decodeStringLiteral("\"a\\n\\t\\\\\\\"b\"");
    REQUIRE(escapes.has_value());
    REQUIRE(*escapes == "a\n\t\\\"b");

    const auto hex = decodeStringLiteral("\"\\x41\"");
    REQUIRE(hex.has_value());
    REQUIRE(*hex == "A");

    const auto unicode = decodeStringLiteral("\"\\u{1F600}\"");
    REQUIRE(unicode.has_value());
    REQUIRE(unicode->size() == 4);
    REQUIRE(static_cast<unsigned char>((*unicode)[0]) == 0xF0);

    REQUIRE_FALSE(decodeStringLiteral("\"unterminated"));
}

TEST_CASE("Parser decodes character literals", "[parser][literals]")
{
    const auto ascii = decodeCharLiteral("'A'");
    REQUIRE(ascii.has_value());
    REQUIRE(*ascii == U'A');

    const auto escape = decodeCharLiteral("'\\n'");
    REQUIRE(escape.has_value());
    REQUIRE(*escape == U'\n');

    const auto unicode = decodeCharLiteral("'\\u{03B1}'");
    REQUIRE(unicode.has_value());
    REQUIRE(*unicode == U'\u03B1');

    REQUIRE_FALSE(decodeCharLiteral("''"));
    REQUIRE_FALSE(decodeCharLiteral("'ab'"));
}
