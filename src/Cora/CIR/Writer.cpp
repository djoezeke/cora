/**
 * @file Writer.cpp
 * @brief Implements CIR `Module` serialization.
 *
 * The payload is built first so its BLAKE3 digest can be sealed into the
 * fixed 52-byte header. All fields are encoded explicitly in little-endian
 * order, making images portable across hosts.
 */

#include <Cora/CIR/Writer.h>
#include <Cora/Cache/Hash.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <ostream>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace cora::cir {
namespace {

/// @brief Serialized image magic, bytes `CORA`.
constexpr std::array<std::uint8_t, 4> c_magic = {'C', 'O', 'R', 'A'};
/// @brief Current serialization version.
constexpr std::uint32_t c_version = 1;
/// @brief Image kind for a chunked CIR module.
constexpr std::uint32_t c_kind = 0;
/// @brief Reserved flags word.
constexpr std::uint32_t c_flags = 0;
/// @brief Size of the fixed image header.
constexpr std::size_t c_header_size = 52;
/**
 * @brief Appends one byte to a byte buffer.
 *
 * @param[in,out] out Destination buffer.
 * @param[in] value Byte to append.
 */
void put_u8(std::vector<std::byte>& out, std::uint8_t value) {
    out.push_back(static_cast<std::byte>(value));
}

/**
 * @brief Appends a 32-bit little-endian word.
 *
 * @param[in,out] out Destination buffer.
 * @param[in] value Value to append.
 */
void put_u32(std::vector<std::byte>& out, std::uint32_t value) {
    for (unsigned shift = 0; shift < 32; shift += 8) {
        put_u8(out, static_cast<std::uint8_t>((value >> shift) & 0xFFu));
    }
}

/**
 * @brief Appends raw bytes.
 *
 * @param[in,out] out Destination buffer.
 * @param[in] data First byte; may be null when `size` is zero.
 * @param[in] size Number of bytes.
 */
void put_bytes(std::vector<std::byte>& out, const void* data,
               std::size_t size) {
    const auto* bytes = static_cast<const std::byte*>(data);
    if (size != 0) {
        out.insert(out.end(), bytes, bytes + size);
    }
}

/// @brief Encoded size of one declaration record.
constexpr std::uint64_t c_decl_record_size =
    4 + 4 + 1 + 1 + 1 + 1 + 32 + 32 + 4 + 4 + 4;
/// @brief Encoded size of one chunk header.
constexpr std::uint64_t c_chunk_header_size = 5ULL * sizeof(std::uint32_t);

/**
 * @brief Adds one payload section size while enforcing the 32-bit limit.
 */
void add_payload_size(std::uint64_t& total, std::uint64_t amount,
                      const char* message) {
    constexpr std::uint64_t kMaxPayload =
        std::numeric_limits<std::uint32_t>::max();
    if (amount > kMaxPayload - total) {
        throw std::length_error(message);
    }
    total += amount;
}

/**
 * @brief Encodes one declaration record.
 *
 * @param[in,out] out Destination buffer.
 * @param[in] decl Declaration to encode.
 * @param[in] name_offset Offset of the declaration name in the name pool.
 * @param[in] owner_offset Offset of the owning type name in the name pool.
 */
void put_decl(std::vector<std::byte>& out, const Decl& decl,
              std::uint32_t name_offset, std::uint32_t owner_offset) {
    constexpr std::size_t kMax32 =
        std::numeric_limits<std::uint32_t>::max();
    const std::size_t name_len = decl.name.size();
    const std::size_t owner_len = decl.owner.size();
    if (name_len > kMax32) {
        throw std::length_error("CIR declaration name is too long");
    }
    if (owner_len > kMax32) {
        throw std::length_error("CIR declaration owner is too long");
    }
    if (static_cast<std::uint8_t>(decl.kind) >
        static_cast<std::uint8_t>(DeclKind::Comptime)) {
        throw std::invalid_argument("CIR declaration kind is invalid");
    }
    put_u32(out, name_offset);
    put_u32(out, static_cast<std::uint32_t>(name_len));
    put_u8(out, static_cast<std::uint8_t>(decl.kind));
    put_u8(out, decl.is_export ? 1 : 0);
    put_u8(out, static_cast<std::uint8_t>(
                    (decl.has_receiver ? 1U : 0U) |
                    (decl.is_extern ? 2U : 0U)));
    put_u8(out, 0);
    put_bytes(out, decl.sig_hash.data(), decl.sig_hash.size());
    put_bytes(out, decl.body_hash.data(), decl.body_hash.size());
    put_u32(out, decl.chunk_index);
    put_u32(out, owner_offset);
    put_u32(out, static_cast<std::uint32_t>(owner_len));
}

/**
 * @brief Encodes the header and payload into a complete image.
 *
 * @param[in] module Module to encode.
 * @return Complete image bytes.
 */
[[nodiscard]] std::vector<std::byte> encode(const Module& module) {
    constexpr std::size_t kMax32 =
        std::numeric_limits<std::uint32_t>::max();
    if (module.line_starts.size() > kMax32 ||
        module.imports.size() > kMax32 ||
        module.decls.size() > kMax32 || module.chunks.size() > kMax32) {
        throw std::length_error("CIR module has too many entries");
    }

    // Validate every section and compute the exact payload size before
    // allocating or emitting anything.
    std::uint64_t expected_payload = 0;
    add_payload_size(expected_payload, sizeof(std::uint32_t),
                     "CIR payload exceeds 4 GiB");
    add_payload_size(
        expected_payload,
        static_cast<std::uint64_t>(module.line_starts.size()) *
            sizeof(std::uint32_t),
        "CIR payload exceeds 4 GiB");

    add_payload_size(expected_payload, sizeof(std::uint32_t),
                     "CIR payload exceeds 4 GiB");
    for (const Import& import : module.imports) {
        if (import.name.size() > kMax32) {
            throw std::length_error("CIR import name is too long");
        }
        add_payload_size(
            expected_payload,
            sizeof(std::uint32_t) + static_cast<std::uint64_t>(import.name.size()),
            "CIR payload exceeds 4 GiB");
    }

    add_payload_size(expected_payload, sizeof(std::uint32_t),
                     "CIR payload exceeds 4 GiB");
    std::uint64_t names_total = 0;
    for (const Decl& decl : module.decls) {
        if (decl.name.size() > kMax32) {
            throw std::length_error("CIR declaration name is too long");
        }
        if (decl.owner.size() > kMax32) {
            throw std::length_error("CIR declaration owner is too long");
        }
        if (decl.chunk_index != NO_DECL &&
            decl.chunk_index >= module.chunks.size()) {
            throw std::invalid_argument(
                "CIR declaration chunk index is out of bounds");
        }
        if (static_cast<std::uint8_t>(decl.kind) >
            static_cast<std::uint8_t>(DeclKind::Comptime)) {
            throw std::invalid_argument("CIR declaration kind is invalid");
        }
        const std::uint64_t entry_bytes =
            static_cast<std::uint64_t>(decl.name.size()) +
            static_cast<std::uint64_t>(decl.owner.size());
        if (entry_bytes > kMax32 - names_total) {
            throw std::length_error(
                "CIR declaration name pool exceeds 32-bit offsets");
        }
        names_total += entry_bytes;
        add_payload_size(expected_payload, c_decl_record_size,
                         "CIR payload exceeds 4 GiB");
    }
    add_payload_size(expected_payload, sizeof(std::uint32_t) + names_total,
                     "CIR payload exceeds 4 GiB");

    add_payload_size(expected_payload, sizeof(std::uint32_t),
                     "CIR payload exceeds 4 GiB");
    for (const Chunk& chunk : module.chunks) {
        if (chunk.data.size() != chunk.op.size() ||
            chunk.src.size() != chunk.op.size()) {
            throw std::length_error("CIR chunk columns are inconsistent");
        }
        if (chunk.op.size() > static_cast<std::size_t>(RESERVED_MIN)) {
            throw std::length_error("CIR chunk has too many instructions");
        }
        if (chunk.extra.size() > kMax32 ||
            chunk.strings.bytes().size() > kMax32 ||
            chunk.strings.lengths().size() > kMax32) {
            throw std::length_error("CIR chunk exceeds 32-bit limits");
        }
        if (chunk.strings.lengths().size() != chunk.strings.offsets().size()) {
            throw std::length_error(
                "CIR string pool columns are inconsistent");
        }
        std::uint64_t string_total = 0;
        for (const std::uint32_t length : chunk.strings.lengths()) {
            if (length == 0) {
                throw std::invalid_argument(
                    "CIR string pool contains an empty string entry");
            }
            if (static_cast<std::uint64_t>(length) >
                chunk.strings.bytes().size() - string_total) {
                throw std::invalid_argument(
                    "CIR string pool sizes are inconsistent");
            }
            string_total += length;
        }
        if (string_total != chunk.strings.bytes().size()) {
            throw std::invalid_argument(
                "CIR string pool sizes are inconsistent");
        }
        for (const Op op : chunk.op) {
            if (static_cast<std::uint8_t>(op) >=
                static_cast<std::uint8_t>(Op::Count)) {
                throw std::invalid_argument(
                    "CIR chunk contains an invalid opcode");
            }
        }
        const std::uint64_t op_count =
            static_cast<std::uint64_t>(chunk.op.size());
        add_payload_size(expected_payload, c_chunk_header_size,
                         "CIR payload exceeds 4 GiB");
        add_payload_size(expected_payload, op_count * 13,
                         "CIR payload exceeds 4 GiB");
        add_payload_size(
            expected_payload,
            static_cast<std::uint64_t>(chunk.extra.size()) *
                sizeof(std::uint32_t),
            "CIR payload exceeds 4 GiB");
        add_payload_size(
            expected_payload,
            static_cast<std::uint64_t>(chunk.strings.lengths().size()) *
                sizeof(std::uint32_t),
            "CIR payload exceeds 4 GiB");
        add_payload_size(
            expected_payload,
            static_cast<std::uint64_t>(chunk.strings.bytes().size()),
            "CIR payload exceeds 4 GiB");
    }

    std::vector<std::byte> payload;
    payload.reserve(static_cast<std::size_t>(expected_payload));

    // line_starts
    put_u32(payload, static_cast<std::uint32_t>(module.line_starts.size()));
    for (const std::uint32_t start : module.line_starts) {
        put_u32(payload, start);
    }

    // imports
    put_u32(payload, static_cast<std::uint32_t>(module.imports.size()));
    for (const Import& import : module.imports) {
        put_u32(payload, static_cast<std::uint32_t>(import.name.size()));
        put_bytes(payload, import.name.data(), import.name.size());
    }

    // decls: fixed records followed by the name pool.
    std::vector<std::byte> names;
    std::vector<std::byte> records;
    names.reserve(static_cast<std::size_t>(names_total));
    records.reserve(module.decls.size() * static_cast<std::size_t>(
                                             c_decl_record_size));
    for (const Decl& decl : module.decls) {
        const std::size_t name_offset = names.size();
        const std::size_t owner_offset = name_offset + decl.name.size();
        put_decl(records, decl, static_cast<std::uint32_t>(name_offset),
                 static_cast<std::uint32_t>(owner_offset));
        put_bytes(names, decl.name.data(), decl.name.size());
        put_bytes(names, decl.owner.data(), decl.owner.size());
    }
    put_u32(payload, static_cast<std::uint32_t>(module.decls.size()));
    payload.insert(payload.end(), records.begin(), records.end());
    put_u32(payload, static_cast<std::uint32_t>(names.size()));
    payload.insert(payload.end(), names.begin(), names.end());

    // chunks: headers, then concatenated payloads.
    put_u32(payload, static_cast<std::uint32_t>(module.chunks.size()));
    for (const Chunk& chunk : module.chunks) {
        put_u32(payload, chunk.decl_src_start);
        put_u32(payload, static_cast<std::uint32_t>(chunk.op.size()));
        put_u32(payload, static_cast<std::uint32_t>(chunk.extra.size()));
        put_u32(payload,
                static_cast<std::uint32_t>(chunk.strings.bytes().size()));
        put_u32(payload,
                static_cast<std::uint32_t>(chunk.strings.lengths().size()));
    }
    for (const Chunk& chunk : module.chunks) {
        for (const Op op : chunk.op) {
            put_u8(payload, static_cast<std::uint8_t>(op));
        }
        for (const InstData& data : chunk.data) {
            put_u32(payload, data.a);
            put_u32(payload, data.b);
        }
        for (const std::uint32_t src : chunk.src) {
            put_u32(payload, src);
        }
        for (const std::uint32_t word : chunk.extra) {
            put_u32(payload, word);
        }
        for (const std::uint32_t length : chunk.strings.lengths()) {
            put_u32(payload, length);
        }
        put_bytes(payload, chunk.strings.bytes().data(),
                  chunk.strings.bytes().size());
    }

    if (payload.size() != expected_payload) {
        throw std::logic_error("CIR payload size changed during encoding");
    }

    const cache::Hash digest = cache::hash_bytes(std::span<const std::uint8_t>(
        reinterpret_cast<const std::uint8_t*>(payload.data()), payload.size()));

    std::vector<std::byte> image;
    image.reserve(c_header_size + payload.size());
    put_bytes(image, c_magic.data(), c_magic.size());
    put_u32(image, c_version);
    put_u32(image, c_kind);
    put_u32(image, c_flags);
    put_u32(image, static_cast<std::uint32_t>(payload.size()));
    put_bytes(image, digest.data(), digest.size());
    image.insert(image.end(), payload.begin(), payload.end());
    return image;
}

}  // namespace

void Writer::write(const Module& module, std::vector<std::byte>& buffer) {
    buffer = encode(module);
}

void Writer::write(const Module& module, std::ostream& os) {
    const std::vector<std::byte> image = encode(module);
    if (image.size() >
        static_cast<std::size_t>(std::numeric_limits<std::streamsize>::max())) {
        throw std::length_error("CIR image exceeds stream size limit");
    }
    os.write(reinterpret_cast<const char*>(image.data()),
             static_cast<std::streamsize>(image.size()));
    if (!os) {
        throw std::runtime_error("failed to write CIR image");
    }
}

}  // namespace cora::cir
