#include <Cora/Cache/Hash.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

#include "CacheTestSupport.h"

namespace
{
    /**
     * @brief Builds the official BLAKE3 test-vector input pattern.
     */
    std::vector<std::uint8_t> pattern_input(std::size_t size)
    {
        std::vector<std::uint8_t> data(size);
        for (std::size_t i = 0; i < size; ++i)
        {
            data[i] = static_cast<std::uint8_t>(i % 251);
        }
        return data;
    }

    /**
     * @brief Returns a byte view over a string.
     */
    std::span<const std::uint8_t> bytes_of(std::string_view text)
    {
        return std::span<const std::uint8_t>(
            reinterpret_cast<const std::uint8_t *>(text.data()), text.size());
    }
} // namespace

TEST_CASE("Hash value semantics", "[cache][hash]")
{
    const cora::cache::Hash zero;
    CHECK(zero.is_zero());
    CHECK(zero.isZero());
    CHECK(zero == cora::cache::Hash::zero());
    CHECK(zero.to_hex() == std::string(64, '0'));
    CHECK(zero.toHex() == zero.to_hex());
    CHECK(zero.size() == cora::cache::Hash::SIZE);
    CHECK(zero.data() == zero.bytes.data());
    CHECK(std::all_of(zero.bytes.begin(), zero.bytes.end(),
                      [](std::uint8_t byte)
                      { return byte == 0; }));

    const auto one =
        cora::cache::Hash::from_hex(std::string(63, '0') + "1");
    REQUIRE(one.has_value());
    CHECK_FALSE(one->is_zero());
    CHECK(zero < *one);
    CHECK(zero <= *one);
    CHECK(*one > zero);
    CHECK(*one >= zero);
    CHECK(zero != *one);
}

TEST_CASE("Hash hex conversion is strict and round-trips", "[cache][hash]")
{
    const std::string lower =
        "000102030405060708090a0b0c0d0e0f"
        "101112131415161718191a1b1c1d1e1f";
    const auto parsed = cora::cache::Hash::from_hex(lower);
    REQUIRE(parsed.has_value());
    CHECK(parsed->to_hex() == lower);
    CHECK(parsed->bytes[0] == 0x00);
    CHECK(parsed->bytes[1] == 0x01);
    CHECK(parsed->bytes[31] == 0x1f);

    std::string upper = lower;
    for (char &ch : upper)
    {
        if (ch >= 'a' && ch <= 'f')
        {
            ch = static_cast<char>(ch - 'a' + 'A');
        }
    }
    const auto parsed_upper = cora::cache::Hash::fromHex(upper);
    REQUIRE(parsed_upper.has_value());
    CHECK(*parsed_upper == *parsed);
    CHECK(parsed_upper->to_hex() == lower);

    CHECK_FALSE(cora::cache::Hash::from_hex(std::string{}).has_value());
    CHECK_FALSE(cora::cache::Hash::from_hex(std::string(63, '0')).has_value());
    CHECK_FALSE(cora::cache::Hash::from_hex(std::string(65, '0')).has_value());

    std::string bad = lower;
    bad[7] = 'g';
    CHECK_FALSE(cora::cache::Hash::from_hex(bad).has_value());

    bad = lower;
    bad[31] = ' ';
    CHECK_FALSE(cora::cache::Hash::from_hex(bad).has_value());

    bad = lower;
    bad[63] = '-';
    CHECK_FALSE(cora::cache::Hash::from_hex(bad).has_value());

    bad = lower;
    bad[10] = '\0';
    CHECK_FALSE(cora::cache::Hash::from_hex(bad).has_value());
}

TEST_CASE("BLAKE3 known vectors", "[cache][hash][blake3]")
{
    using cora::cache::hash_bytes;

    CHECK(hash_bytes(std::string_view{}).to_hex() ==
          "af1349b9f5f9a1a6a0404dea36dcc9499bcb25c9adc112b7cc9a93cae41f3262");
    CHECK(hash_bytes(std::string_view{"abc"}).to_hex() ==
          "6437b3ac38465133ffb63b75273a8db548c558465d79db03fd359c6cd5bd9d85");

    const std::vector<std::uint8_t> input_1024 = pattern_input(1024);
    CHECK(hash_bytes(std::span<const std::uint8_t>(input_1024)).to_hex() ==
          "42214739f095a406f3fc83deb889744ac00df831c10daa55189b5d121c855af7");

    const std::vector<std::uint8_t> input_1025 = pattern_input(1025);
    CHECK(hash_bytes(std::span<const std::uint8_t>(input_1025)).to_hex() ==
          "d00278ae47eb27b34faecf67b4fe263f82d5412916c1ffd97c8cb7fb814b8444");
}

TEST_CASE("Hasher streaming matches single-shot hashing", "[cache][hasher]")
{
    const std::vector<std::uint8_t> data = pattern_input(8193);
    const cora::cache::Hash expected =
        cora::cache::hash_bytes(std::span<const std::uint8_t>(data));
    const std::array<std::size_t, 8> chunk_sizes{1, 63, 64, 65,
                                                 1023, 1024, 1025, 4096};

    for (const std::size_t chunk_size : chunk_sizes)
    {
        cora::cache::Hasher hasher;
        std::size_t offset = 0;
        while (offset < data.size())
        {
            const std::size_t count =
                std::min(chunk_size, data.size() - offset);
            hasher.update(
                std::span<const std::uint8_t>(data.data() + offset, count));
            offset += count;
        }
        CHECK(hasher.finalize() == expected);
    }

    cora::cache::Hasher irregular;
    std::size_t offset = 0;
    std::size_t step = 1;
    while (offset < data.size())
    {
        const std::size_t count = std::min(step, data.size() - offset);
        irregular.update(
            std::span<const std::uint8_t>(data.data() + offset, count));
        offset += count;
        step = (step * 37 + 11) % 521 + 1;
    }
    CHECK(irregular.finalize() == expected);
}

TEST_CASE("Hasher raw byte overloads agree", "[cache][hasher]")
{
    const std::array<std::uint8_t, 5> bytes{1, 2, 3, 4, 5};
    const cora::cache::Hash expected =
        cora::cache::hash_bytes(std::span<const std::uint8_t>(bytes));

    cora::cache::Hasher span_hasher;
    span_hasher.update(std::span<const std::uint8_t>(bytes));
    CHECK(span_hasher.finalize() == expected);

    const std::array<std::byte, 5> raw_bytes{
        static_cast<std::byte>(1), static_cast<std::byte>(2),
        static_cast<std::byte>(3), static_cast<std::byte>(4),
        static_cast<std::byte>(5)};
    cora::cache::Hasher byte_hasher;
    byte_hasher.update(std::span<const std::byte>(raw_bytes));
    CHECK(byte_hasher.finalize() == expected);

    cora::cache::Hasher void_hasher;
    void_hasher.update(bytes.data(), bytes.size());
    CHECK(void_hasher.finalize() == expected);

    cora::cache::Hasher empty_hasher;
    empty_hasher.update(nullptr, 0);
    CHECK(empty_hasher.finalize() ==
          cora::cache::hash_bytes(std::string_view{}));
}

TEST_CASE("Hasher integer updates use little-endian", "[cache][hasher]")
{
    const std::array<std::uint8_t, 1> u8_le{0xab};
    cora::cache::Hasher u8_hasher;
    u8_hasher.update_u8(0xab);
    CHECK(u8_hasher.finalize() ==
          cora::cache::hash_bytes(std::span<const std::uint8_t>(u8_le)));

    const std::array<std::uint8_t, 2> u16_le{0x02, 0x01};
    cora::cache::Hasher u16_hasher;
    u16_hasher.update_u16(0x0102);
    CHECK(u16_hasher.finalize() ==
          cora::cache::hash_bytes(std::span<const std::uint8_t>(u16_le)));

    const std::array<std::uint8_t, 4> u32_le{0x04, 0x03, 0x02, 0x01};
    cora::cache::Hasher u32_hasher;
    u32_hasher.update_u32(0x01020304);
    CHECK(u32_hasher.finalize() ==
          cora::cache::hash_bytes(std::span<const std::uint8_t>(u32_le)));

    const std::array<std::uint8_t, 8> u64_le{0x08, 0x07, 0x06, 0x05,
                                             0x04, 0x03, 0x02, 0x01};
    cora::cache::Hasher u64_hasher;
    u64_hasher.update_u64(0x0102030405060708ULL);
    CHECK(u64_hasher.finalize() ==
          cora::cache::hash_bytes(std::span<const std::uint8_t>(u64_le)));

    cora::cache::Hasher prefixed;
    prefixed.update_str("abc");
    cora::cache::Hasher manual;
    manual.update_u32(3);
    manual.update(std::string_view{"abc"});
    CHECK(prefixed.finalize() == manual.finalize());

    const cora::cache::Hash digest = cora::cache::hash_bytes("abc");
    cora::cache::Hasher hash_update;
    hash_update.update_hash(digest);
    cora::cache::Hasher bytes_update;
    bytes_update.update(std::span<const std::uint8_t>(digest.bytes));
    CHECK(hash_update.finalize() == bytes_update.finalize());
}

TEST_CASE("Hasher reset and domain separation", "[cache][hasher]")
{
    constexpr std::string_view context =
        "BLAKE3 2019-12-27 16:29:52 test vectors context";
    const cora::cache::Hash empty_derived =
        cora::cache::derive_key(context, std::string_view{});
    CHECK(empty_derived.to_hex() ==
          "2cc39783c223154fea8dfb7c1b1660f2ac2dcbd1c1de8277b0b0dd39b7e50d7d");
    CHECK(empty_derived !=
          cora::cache::hash_bytes(std::string_view{}));

    CHECK(cora::cache::derive_key("cora-k-cir-v1", "abc") !=
          cora::cache::derive_key("cora-iface-v1", "abc"));

    cora::cache::Hasher hasher;
    hasher.update("abc");
    CHECK(hasher.finalize() == cora::cache::hash_bytes("abc"));
    hasher.reset();
    CHECK(hasher.finalize() == cora::cache::hash_bytes(std::string_view{}));

    cora::cache::Hasher derived = cora::cache::Hasher::derive(context);
    derived.update("abc");
    CHECK(derived.finalize() == cora::cache::derive_key(context, "abc"));
    derived.reset();
    CHECK(derived.finalize() == empty_derived);

    const std::vector<std::uint8_t> data = pattern_input(4096);
    cora::cache::Hasher chunked = cora::cache::Hasher::derive(context);
    chunked.update(std::span<const std::uint8_t>(data.data(), 1000));
    chunked.update(std::span<const std::uint8_t>(data.data() + 1000,
                                                 data.size() - 1000));
    CHECK(chunked.finalize() ==
          cora::cache::derive_key(context,
                                  std::span<const std::uint8_t>(data)));
}

TEST_CASE("hash_file streams file contents", "[cache][hash][file]")
{
    cora::test::TempDir directory;
    const std::filesystem::path path = directory / "data.bin";
    const std::string content(200000, 'x');
    cora::test::write_text(path, content);

    const std::optional<cora::cache::Hash> actual =
        cora::cache::hash_file(path);
    REQUIRE(actual.has_value());
    CHECK(*actual == cora::cache::hash_bytes(bytes_of(content)));

    CHECK_FALSE(cora::cache::hash_file(directory / "missing.bin").has_value());
    CHECK_FALSE(cora::cache::hash_file(directory.path()).has_value());
}

TEST_CASE("std::hash supports Hash containers", "[cache][hash]")
{
    std::unordered_set<cora::cache::Hash> values;
    const cora::cache::Hash digest = cora::cache::hash_bytes("abc");
    values.insert(digest);
    CHECK(values.contains(digest));
    CHECK(values.find(digest) != values.end());
}
