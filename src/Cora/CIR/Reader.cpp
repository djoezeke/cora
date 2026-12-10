/**
 * @file Reader.cpp
 * @brief Implements owning and borrowed deserialization of CIR images.
 *
 * The owning path reads the fixed header and each section into a temporary
 * `CIR`, validates section counts and references, runs the verifier, and only
 * then replaces the caller's representation. The borrowed path validates the
 * image in place and decodes fields explicitly in little-endian order.
 */

#include <Cora/CIR/Reader.h>
#include <Cora/CIR/Verifier.h>

#include <bit>
#include <limits>
#include <span>
#include <stdexcept>
#include <string>

namespace cora::cir
{
    namespace
    {
#pragma pack(push, 1)
        /**
         * @brief Fixed-size serialized image header.
         *
         * Field values are host-order after reading because the owning reader
         * requires a little-endian host; the borrowed view decodes explicitly.
         */
        struct DiskHeader
        {
            uint32_t magic = 0;                ///< Format magic (`CIR2`).
            uint16_t version = 0;              ///< Format version.
            uint16_t header_size = 0;          ///< Header size in bytes.
            uint32_t instruction_count = 0;    ///< Number of instruction records.
            uint32_t extra_count = 0;          ///< Number of extra payload words.
            uint32_t string_bytes_count = 0;   ///< String-pool size in bytes.
            uint32_t source_file_id = 0;       ///< Stable source-file identifier.
            uint32_t source_file_name_offset = 0; ///< Source path string offset.
            uint64_t payload_size = 0;         ///< Total payload bytes after header.
        };
#pragma pack(pop)
        static_assert(sizeof(DiskHeader) == 36);

        /**
         * @brief Reads exactly `size` bytes or throws.
         *
         * @param[in,out] input Stream positioned at the section to read.
         * @param[out] data Destination buffer; may be null when `size` is zero.
         * @param[in] size Number of bytes to read.
         * @throws std::length_error When `size` exceeds stream limits.
         * @throws std::runtime_error When the stream is truncated.
         */
        void read_bytes(std::istream &input, void *data, size_t size)
        {
            if (size > static_cast<size_t>(
                           std::numeric_limits<std::streamsize>::max()))
            {
                throw std::length_error("CIR section exceeds stream size limit");
            }
            if (size != 0)
            {
                input.read(static_cast<char *>(data),
                           static_cast<std::streamsize>(size));
            }
            if (!input)
            {
                throw std::runtime_error("truncated CIR file");
            }
        }

        /**
         * @brief Decodes a 32-bit little-endian word.
         *
         * @param[in] bytes Pointer to four encoded bytes.
         * @return Decoded host-order value.
         */
        [[nodiscard]] uint32_t read_u32(const std::byte *bytes) noexcept
        {
            return std::to_integer<uint32_t>(bytes[0]) |
                   (std::to_integer<uint32_t>(bytes[1]) << 8) |
                   (std::to_integer<uint32_t>(bytes[2]) << 16) |
                   (std::to_integer<uint32_t>(bytes[3]) << 24);
        }

        /**
         * @brief Decodes a 64-bit little-endian word.
         *
         * @param[in] bytes Pointer to eight encoded bytes.
         * @return Decoded host-order value.
         */
        [[nodiscard]] uint64_t read_u64(const std::byte *bytes) noexcept
        {
            uint64_t value = 0;
            for (unsigned int index = 0; index < 8; ++index)
            {
                value |= static_cast<uint64_t>(
                             std::to_integer<uint8_t>(bytes[index]))
                         << (index * 8);
            }
            return value;
        }

        /**
         * @brief Parses the optional typed-value and CFG metadata section.
         *
         * Validates the section magic/version, count consistency, type
         * references, and terminator encoding before installing the tables.
         *
         * @param[in,out] cir Representation receiving the metadata.
         * @param[in] bytes Section bytes, starting at the `TYPE` magic.
         * @throws std::runtime_error When the section is truncated, malformed,
         *         or contains out-of-range type references.
         */
        void read_type_section(CIR &cir, std::span<const std::byte> bytes)
        {
            if (bytes.size() < 20)
            {
                throw std::runtime_error("truncated CIR type section");
            }
            const uint32_t magic = read_u32(bytes.data());
            const uint32_t version = read_u32(bytes.data() + 4);
            if (magic != 0x45505954u || version != 1u)
            {
                throw std::runtime_error("invalid CIR type section");
            }
            const uint32_t type_count = read_u32(bytes.data() + 8);
            const uint32_t value_count = read_u32(bytes.data() + 12);
            const uint32_t block_count = read_u32(bytes.data() + 16);
            if (type_count == 0 ||
                value_count != cir.instructions.size() ||
                block_count != cir.instructions.size())
            {
                throw std::runtime_error("invalid CIR type-section counts");
            }

            std::size_t position = 20;
            auto require = [&](std::size_t count)
            {
                if (count > bytes.size() - position)
                {
                    throw std::runtime_error("truncated CIR type section");
                }
            };
            auto read_string = [&]() -> std::string
            {
                require(4);
                const uint32_t length = read_u32(bytes.data() + position);
                position += 4;
                require(length);
                std::string value(
                    reinterpret_cast<const char *>(bytes.data() + position),
                    length);
                position += length;
                return value;
            };

            cir.type_table.clear();
            cir.type_table.reserve(type_count);
            for (uint32_t index = 0; index < type_count; ++index)
            {
                require(32);
                TypeInfo info;
                info.kind = static_cast<TypeKind>(
                    std::to_integer<uint8_t>(bytes[position]));
                const uint8_t flags =
                    std::to_integer<uint8_t>(bytes[position + 1]);
                info.is_signed = (flags & 1u) != 0;
                info.bit_width = static_cast<uint16_t>(
                    std::to_integer<uint8_t>(bytes[position + 2]) |
                    (std::to_integer<uint8_t>(bytes[position + 3]) << 8));
                info.element = read_u32(bytes.data() + position + 4);
                info.length = read_u64(bytes.data() + position + 8);
                info.result = read_u32(bytes.data() + position + 16);
                const uint32_t param_count =
                    read_u32(bytes.data() + position + 20);
                const uint32_t field_count =
                    read_u32(bytes.data() + position + 24);
                const uint32_t display_length =
                    read_u32(bytes.data() + position + 28);
                position += 32;

                require(static_cast<std::size_t>(param_count) * 4);
                info.params.reserve(param_count);
                for (uint32_t param = 0; param < param_count; ++param)
                {
                    info.params.push_back(read_u32(bytes.data() + position));
                    position += 4;
                }

                info.fields.reserve(field_count);
                for (uint32_t field = 0; field < field_count; ++field)
                {
                    FieldInfo field_info;
                    field_info.name = read_string();
                    require(8);
                    field_info.type = read_u32(bytes.data() + position);
                    field_info.offset = read_u32(bytes.data() + position + 4);
                    position += 8;
                    info.fields.push_back(std::move(field_info));
                }

                require(display_length);
                info.display.assign(
                    reinterpret_cast<const char *>(bytes.data() + position),
                    display_length);
                position += display_length;
                cir.type_table.push_back(std::move(info));
            }

            if (cir.type_table.empty() ||
                cir.type_table[0].kind != TypeKind::Invalid)
            {
                throw std::runtime_error("invalid CIR type table");
            }
            for (const TypeInfo &info : cir.type_table)
            {
                if (info.element >= type_count || info.result >= type_count)
                {
                    throw std::runtime_error("invalid CIR type reference");
                }
                for (uint32_t param : info.params)
                {
                    if (param >= type_count)
                    {
                        throw std::runtime_error("invalid CIR type reference");
                    }
                }
                for (const FieldInfo &field : info.fields)
                {
                    if (field.type >= type_count)
                    {
                        throw std::runtime_error("invalid CIR type reference");
                    }
                }
            }

            cir.value_info.resize(value_count);
            for (uint32_t index = 0; index < value_count; ++index)
            {
                require(8);
                ValueInfo info;
                info.type = read_u32(bytes.data() + position);
                const uint8_t flags =
                    std::to_integer<uint8_t>(bytes[position + 4]);
                info.is_place = (flags & 1u) != 0;
                position += 8;
                if (info.type >= type_count)
                {
                    throw std::runtime_error("invalid CIR value type");
                }
                cir.value_info[index] = info;
            }

            cir.block_info.resize(block_count);
            for (uint32_t index = 0; index < block_count; ++index)
            {
                require(12);
                BlockInfo info;
                info.terminator = static_cast<TerminatorKind>(
                    std::to_integer<uint8_t>(bytes[position]));
                const uint32_t argument_count =
                    read_u32(bytes.data() + position + 4);
                const uint32_t successor_count =
                    read_u32(bytes.data() + position + 8);
                position += 12;
                require(static_cast<std::size_t>(argument_count) * 4 +
                        static_cast<std::size_t>(successor_count) * 4);
                info.arguments.reserve(argument_count);
                for (uint32_t argument = 0; argument < argument_count;
                     ++argument)
                {
                    info.arguments.push_back(read_u32(bytes.data() + position));
                    position += 4;
                }
                info.successors.reserve(successor_count);
                for (uint32_t successor = 0; successor < successor_count;
                     ++successor)
                {
                    info.successors.push_back(read_u32(bytes.data() + position));
                    position += 4;
                }
                cir.block_info[index] = std::move(info);
            }

            if (position != bytes.size())
            {
                throw std::runtime_error("trailing bytes in CIR type section");
            }
        }
    } // namespace

    void Reader::read(CIR &cir, std::istream &is)
    {
        if (std::endian::native != std::endian::little)
        {
            throw std::runtime_error(
                "CIR disk reading currently requires a little-endian host");
        }

        DiskHeader header;
        read_bytes(is, &header, sizeof(header));
        if (header.magic != 0x32524943 || header.version != 2 ||
            header.header_size != sizeof(DiskHeader))
        {
            throw std::runtime_error("invalid CIR file header");
        }
        const uint64_t base_payload =
            static_cast<uint64_t>(header.instruction_count) *
                sizeof(PackedInst) +
            static_cast<uint64_t>(header.extra_count) * sizeof(uint32_t) +
            header.string_bytes_count +
            static_cast<uint64_t>(header.instruction_count) *
                sizeof(PackedLazySrcLoc);
        if (header.payload_size < base_payload ||
            header.payload_size > std::numeric_limits<size_t>::max() ||
            header.payload_size > static_cast<uint64_t>(
                                     std::numeric_limits<std::streamsize>::max()))
        {
            throw std::runtime_error("invalid CIR section sizes");
        }
        const uint64_t trailing_size = header.payload_size - base_payload;
        const std::ios::iostate original_state = is.rdstate();
        const std::streampos data_start = is.tellg();
        if (data_start == std::streampos(-1))
        {
            is.clear(original_state);
        }
        else
        {
            is.seekg(0, std::ios::end);
            if (is)
            {
                const std::streampos file_end = is.tellg();
                if (file_end == std::streampos(-1) || file_end < data_start)
                {
                    throw std::runtime_error("cannot determine CIR stream size");
                }
                const auto available =
                    static_cast<uint64_t>(file_end - data_start);
                is.seekg(data_start);
                if (!is || available < header.payload_size)
                {
                    throw std::runtime_error("truncated CIR file");
                }
            }
            else
            {
                is.clear(original_state);
                is.seekg(data_start);
                if (!is)
                {
                    throw std::runtime_error("cannot restore CIR stream position");
                }
            }
        }

        CIR loaded;
        loaded.instructions.resize(header.instruction_count);
        loaded.extra.resize(header.extra_count);
        loaded.string_bytes.resize(header.string_bytes_count);
        loaded.source_locations.resize(header.instruction_count);
        loaded.source_file_id = header.source_file_id;
        loaded.source_file_name_offset = header.source_file_name_offset;

        read_bytes(is, loaded.instructions.data(),
                   loaded.instructions.size() * sizeof(PackedInst));
        read_bytes(is, loaded.extra.data(),
                   loaded.extra.size() * sizeof(uint32_t));
        read_bytes(is, loaded.string_bytes.data(), loaded.string_bytes.size());
        read_bytes(is, loaded.source_locations.data(),
                   loaded.source_locations.size() * sizeof(PackedLazySrcLoc));
        if (trailing_size != 0)
        {
            std::vector<std::byte> trailing(static_cast<std::size_t>(trailing_size));
            read_bytes(is, trailing.data(), trailing.size());
            read_type_section(loaded,
                              std::span<const std::byte>(trailing.data(),
                                                         trailing.size()));
        }

        std::string verification_error;
        if (!Verifier::verify(loaded, verification_error))
        {
            throw std::runtime_error("invalid CIR data: " + verification_error);
        }
        cir = std::move(loaded);
    }

} // namespace cora::cir
