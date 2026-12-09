#include <Cora/CIR/Reader.h>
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
            uint32_t magic = 0;
            uint16_t version = 0;
            uint16_t header_size = 0;
            uint32_t instruction_count = 0;
            uint32_t extra_count = 0;
            uint32_t string_bytes_count = 0;
            uint32_t source_file_id = 0;
            uint32_t source_file_name_offset = 0;
            uint64_t payload_size = 0;
        };
#pragma pack(pop)
        static_assert(sizeof(DiskHeader) == 36);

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
        const uint64_t expected_payload =
            static_cast<uint64_t>(header.instruction_count) *
                sizeof(PackedInst) +
            static_cast<uint64_t>(header.extra_count) * sizeof(uint32_t) +
            header.string_bytes_count +
            static_cast<uint64_t>(header.instruction_count) *
                sizeof(PackedLazySrcLoc);
        if (header.payload_size != expected_payload ||
            expected_payload > std::numeric_limits<size_t>::max() ||
            expected_payload > static_cast<uint64_t>(
                                   std::numeric_limits<std::streamsize>::max()))
        {
            throw std::runtime_error("invalid CIR section sizes");
        }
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
                if (!is || available < expected_payload)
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

        std::string verification_error;
        if (!Verifier::verify(loaded, verification_error))
        {
            throw std::runtime_error("invalid CIR data: " + verification_error);
        }
        cir = std::move(loaded);
    }

} // namespace cora::cir
