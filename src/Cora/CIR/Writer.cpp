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
        struct DiskHeader
        {
            uint32_t magic = 0x32524943; // CIR2 in little-endian byte order
            uint16_t version = 2;
            uint16_t header_size = 36;
            uint32_t instruction_count = 0;
            uint32_t extra_count = 0;
            uint32_t string_bytes_count = 0;
            uint32_t source_file_id = 0;
            uint32_t source_file_name_offset = 0;
            uint64_t payload_size = 0;
        };
#pragma pack(pop)
        static_assert(sizeof(DiskHeader) == 36);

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
                sizeof(PackedLazySrcLoc);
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
    }

} // namespace cora::cir
