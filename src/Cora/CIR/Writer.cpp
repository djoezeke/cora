/**
 * @file Writer.cpp
 * @brief Implements CIR serialization into the versioned little-endian image.
 *
 * The writer validates the representation before emitting anything, then
 * writes a fixed header followed by instruction records, extra payload words,
 * the string pool, per-instruction source records, and the typed/CFG metadata
 * section. Sizes are computed up front so the header payload length is exact.
 */

#include <Cora/CIR/Writer.h>
#include <Cora/CIR/Verifier.h>

#include <bit>
#include <limits>
#include <stdexcept>

namespace cora::cir
{
    namespace
    {
#pragma pack(push, 1)
        /**
         * @brief Fixed-size header written at the start of every image.
         */
        struct DiskHeader
        {
            uint32_t magic = 0x32524943; // CIR2 in little-endian byte order
            uint16_t version = 2;              ///< Current format version.
            uint16_t header_size = 36;         ///< Header size in bytes.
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
         * @brief Writes exactly `size` bytes or throws.
         *
         * @param[in,out] out Destination stream.
         * @param[in] data Source buffer; may be null when `size` is zero.
         * @param[in] size Number of bytes to write.
         * @throws std::length_error When `size` exceeds stream limits.
         * @throws std::runtime_error When the stream rejects the write.
         */
        void write_bytes(std::ostream &out, const void *data, size_t size)
        {
            if (size > static_cast<size_t>(
                           std::numeric_limits<std::streamsize>::max()))
            {
                throw std::length_error("CIR section exceeds stream size limit");
            }
            if (size != 0)
            {
                out.write(static_cast<const char *>(data),
                          static_cast<std::streamsize>(size));
            }
            if (!out)
            {
                throw std::runtime_error("failed to write CIR data");
            }
        }

        /**
         * @brief Writes a 32-bit word in host (little-endian) order.
         *
         * @param[in,out] out Destination stream.
         * @param[in] value Value to encode.
         */
        void write_u32(std::ostream &out, uint32_t value)
        {
            write_bytes(out, &value, sizeof(value));
        }

        /**
         * @brief Writes a 64-bit word in host (little-endian) order.
         *
         * @param[in,out] out Destination stream.
         * @param[in] value Value to encode.
         */
        void write_u64(std::ostream &out, uint64_t value)
        {
            write_bytes(out, &value, sizeof(value));
        }

        /**
         * @brief Computes the exact encoded size of the typed/CFG section.
         *
         * @param[in] cir Representation to measure.
         * @return Section size in bytes, including the 20-byte subsection header.
         */
        [[nodiscard]] uint64_t type_section_size(const CIR &cir)
        {
            uint64_t size = 20; // magic, version, type/value/block counts
            for (const TypeInfo &info : cir.type_table)
            {
                size += 32;
                size += static_cast<uint64_t>(info.params.size()) * 4;
                for (const FieldInfo &field : info.fields)
                {
                    size += 12 + field.name.size();
                }
                size += info.display.size();
            }
            size += static_cast<uint64_t>(cir.value_info.size()) * 8;
            for (const BlockInfo &info : cir.block_info)
            {
                size += 12;
                size += static_cast<uint64_t>(info.arguments.size()) * 4;
                size += static_cast<uint64_t>(info.successors.size()) * 4;
            }
            return size;
        }

        /**
         * @brief Writes the typed-value and CFG metadata section.
         *
         * The section starts with the `TYPE` magic, a version word, and the
         * type/value/block counts, followed by fixed-size type records, value
         * records, and block records with variable-length tails.
         *
         * @param[in,out] out Destination stream.
         * @param[in] cir Representation supplying the tables.
         */
        void write_type_section(std::ostream &out, const CIR &cir)
        {
            write_u32(out, 0x45505954u); // "TYPE"
            write_u32(out, 1u);
            write_u32(out, static_cast<uint32_t>(cir.type_table.size()));
            write_u32(out, static_cast<uint32_t>(cir.value_info.size()));
            write_u32(out, static_cast<uint32_t>(cir.block_info.size()));

            for (const TypeInfo &info : cir.type_table)
            {
                write_bytes(out, &info.kind, sizeof(info.kind));
                const uint8_t flags = info.is_signed ? 1u : 0u;
                write_bytes(out, &flags, sizeof(flags));
                write_bytes(out, &info.bit_width, sizeof(info.bit_width));
                write_u32(out, info.element);
                write_u64(out, info.length);
                write_u32(out, info.result);
                write_u32(out, static_cast<uint32_t>(info.params.size()));
                write_u32(out, static_cast<uint32_t>(info.fields.size()));
                write_u32(out, static_cast<uint32_t>(info.display.size()));
                for (uint32_t param : info.params)
                {
                    write_u32(out, param);
                }
                for (const FieldInfo &field : info.fields)
                {
                    write_u32(out, static_cast<uint32_t>(field.name.size()));
                    write_bytes(out, field.name.data(), field.name.size());
                    write_u32(out, field.type);
                    write_u32(out, field.offset);
                }
                write_bytes(out, info.display.data(), info.display.size());
            }
            for (const ValueInfo &info : cir.value_info)
            {
                write_u32(out, info.type);
                const uint8_t flags = info.is_place ? 1u : 0u;
                write_bytes(out, &flags, sizeof(flags));
                const uint8_t padding[3] = {0, 0, 0};
                write_bytes(out, padding, sizeof(padding));
            }
            for (const BlockInfo &info : cir.block_info)
            {
                const uint8_t terminator =
                    static_cast<uint8_t>(info.terminator);
                write_bytes(out, &terminator, sizeof(terminator));
                const uint8_t padding[3] = {0, 0, 0};
                write_bytes(out, padding, sizeof(padding));
                write_u32(out, static_cast<uint32_t>(info.arguments.size()));
                write_u32(out, static_cast<uint32_t>(info.successors.size()));
                for (uint32_t argument : info.arguments)
                {
                    write_u32(out, argument);
                }
                for (uint32_t successor : info.successors)
                {
                    write_u32(out, successor);
                }
            }
        }
    } // namespace

    void Writer::write(const CIR &cir, std::ostream &os)
    {
        if (std::endian::native != std::endian::little)
        {
            throw std::runtime_error(
                "CIR disk writing currently requires a little-endian host");
        }
        if (!cir.invariants_hold() ||
            cir.size() > std::numeric_limits<uint32_t>::max() ||
            cir.extra.size() > std::numeric_limits<uint32_t>::max() ||
            cir.string_bytes.size() > std::numeric_limits<uint32_t>::max())
        {
            throw std::runtime_error("cannot serialize invalid or oversized CIR");
        }
        std::string verification_error;
        if (!Verifier::verify(cir, verification_error))
        {
            throw std::runtime_error("cannot serialize invalid CIR: " +
                                     verification_error);
        }

        const uint64_t payload_size =
            static_cast<uint64_t>(cir.instructions.size()) *
                sizeof(PackedInst) +
            static_cast<uint64_t>(cir.extra.size()) * sizeof(uint32_t) +
            cir.string_bytes.size() +
            static_cast<uint64_t>(cir.source_locations.size()) *
                sizeof(PackedLazySrcLoc) +
            type_section_size(cir);
        DiskHeader header;
        header.instruction_count = static_cast<uint32_t>(cir.size());
        header.extra_count = static_cast<uint32_t>(cir.extra.size());
        header.string_bytes_count =
            static_cast<uint32_t>(cir.string_bytes.size());
        header.source_file_id = cir.source_file_id;
        header.source_file_name_offset = cir.source_file_name_offset;
        header.payload_size = payload_size;

        write_bytes(os, &header, sizeof(header));
        write_bytes(os, cir.instructions.data(),
                    cir.instructions.size() * sizeof(PackedInst));
        write_bytes(os, cir.extra.data(), cir.extra.size() * sizeof(uint32_t));
        write_bytes(os, cir.string_bytes.data(), cir.string_bytes.size());
        write_bytes(os, cir.source_locations.data(),
                    cir.source_locations.size() * sizeof(PackedLazySrcLoc));
        write_type_section(os, cir);
    }

} // namespace cora::cir
