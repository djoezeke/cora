#include <Cora/CIR/CIR.h>

#include <limits>
#include <stdexcept>

namespace cora::cir
{
    namespace
    {
        constexpr size_t kDiskHeaderSize = 36;

        uint32_t read_u32_le(const std::byte *bytes) noexcept
        {
            return std::to_integer<uint32_t>(bytes[0]) |
                   (std::to_integer<uint32_t>(bytes[1]) << 8) |
                   (std::to_integer<uint32_t>(bytes[2]) << 16) |
                   (std::to_integer<uint32_t>(bytes[3]) << 24);
        }

        uint64_t read_u64_le(const std::byte *bytes) noexcept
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

        bool valid_string_offset(std::span<const std::byte> bytes,
                                 size_t strings_offset, uint32_t strings_size,
                                 uint32_t offset) noexcept
        {
            if (offset >= strings_size)
            {
                return false;
            }
            for (uint32_t index = offset; index < strings_size; ++index)
            {
                if (bytes[strings_offset + index] == std::byte{0})
                {
                    return true;
                }
            }
            return false;
        }
    } // namespace

    // ===========================================================================
    // Inst::tag_name
    // ===========================================================================
    const char *Inst::tag_name(Tag tag) noexcept
    {
        switch (tag)
        {
        case Tag::int_literal:
            return "int_literal";
        case Tag::float_literal:
            return "float_literal";
        case Tag::string_literal:
            return "string_literal";
        case Tag::bool_literal:
            return "bool_literal";
        case Tag::char_literal:
            return "char_literal";
        case Tag::null_literal:
            return "null_literal";
        case Tag::add:
            return "add";
        case Tag::sub:
            return "sub";
        case Tag::mul:
            return "mul";
        case Tag::div:
            return "div";
        case Tag::mod:
            return "mod";
        case Tag::bit_and:
            return "bit_and";
        case Tag::bit_or:
            return "bit_or";
        case Tag::bit_xor:
            return "bit_xor";
        case Tag::shl:
            return "shl";
        case Tag::shr:
            return "shr";
        case Tag::eq:
            return "eq";
        case Tag::neq:
            return "neq";
        case Tag::lt:
            return "lt";
        case Tag::lte:
            return "lte";
        case Tag::gt:
            return "gt";
        case Tag::gte:
            return "gte";
        case Tag::and_:
            return "and";
        case Tag::or_:
            return "or";
        case Tag::neg:
            return "neg";
        case Tag::not_:
            return "not";
        case Tag::bit_not:
            return "bit_not";
        case Tag::function:
            return "function";
        case Tag::symbol:
            return "symbol";
        case Tag::param:
            return "param";
        case Tag::alloca:
            return "alloca";
        case Tag::store:
            return "store";
        case Tag::load:
            return "load";
        case Tag::aggregate_init:
            return "aggregate_init";
        case Tag::field_access:
            return "field_access";
        case Tag::index:
            return "index";
        case Tag::addr_of:
            return "addr_of";
        case Tag::deref:
            return "deref";
        case Tag::call:
            return "call";
        case Tag::ret:
            return "ret";
        case Tag::block:
            return "block";
        case Tag::loop:
            return "loop";
        case Tag::br:
            return "br";
        case Tag::condbr:
            return "condbr";
        case Tag::invalid:
            return "invalid";
        }
        return "unknown";
    }

    // ===========================================================================
    // resolve_lazy_src
    // ===========================================================================
    SrcLoc resolve_lazy_src(LazySrcLoc lazy, const Decl &decl) noexcept
    {
        switch (lazy.tag)
        {
        case LazySrcLoc::Tag::Unneeded:
        case LazySrcLoc::Tag::EntireFile:
            return SrcLoc{decl.file_id, decl.byte_offset};

        case LazySrcLoc::Tag::ByteAbs:
            return SrcLoc{decl.file_id, lazy.abs};

        case LazySrcLoc::Tag::TokenAbs:
        case LazySrcLoc::Tag::NodeAbs:
            // Token/Node offsets are not byte offsets; report the Decl base.
            return SrcLoc{decl.file_id, decl.byte_offset};

        case LazySrcLoc::Tag::ByteOffset:
            return SrcLoc{decl.file_id, decl.byte_offset + lazy.offset};

        case LazySrcLoc::Tag::TokenOffset:
            return SrcLoc{decl.file_id, decl.byte_offset};

        case LazySrcLoc::Tag::NodeOffset:
        case LazySrcLoc::Tag::NodeOffsetBinLhs:
        case LazySrcLoc::Tag::NodeOffsetBinRhs:
            return SrcLoc{decl.file_id,
                          decl.byte_offset +
                              static_cast<uint32_t>(lazy.node_offset)};
        }
        return SrcLoc{decl.file_id, decl.byte_offset};
    }

    // ===========================================================================
    // CIR — construction
    // ===========================================================================
    CIR::CIR()
    {
        // Reserve index 0 as "no string" sentinel.
        string_bytes.push_back('\0');
    }

    // ===========================================================================
    // CIR — instruction emission
    // ===========================================================================
    InstRef CIR::push(Inst::Tag tag, Inst::Data d)
    {
        if (instructions.size() >= std::numeric_limits<uint32_t>::max())
        {
            throw std::length_error("CIR instruction index limit exceeded");
        }
        const uint32_t idx = static_cast<uint32_t>(instructions.size());
        instructions.push_back(PackedInst{tag, d});
        source_locations.push_back(PackedLazySrcLoc{});
        return InstRef::make(idx);
    }

    InstRef CIR::push_with_src(Inst::Tag tag, Inst::Data d, LazySrcLoc src)
    {
        InstRef ref = push(tag, d);
        set_src(ref.index, src);
        return ref;
    }

    void CIR::reserve(size_t instruction_count, size_t extra_count,
                      size_t string_bytes_count)
    {
        instructions.reserve(instruction_count);
        source_locations.reserve(instruction_count);
        extra.reserve(extra_count);
        string_bytes.reserve(string_bytes_count);
    }

    // ===========================================================================
    // CIR — accessors
    // ===========================================================================
    Inst::Tag CIR::tag(InstRef ref) const
    {
        assert(ref.valid() && ref.index < instructions.size() &&
               "invalid InstRef");
        return instructions[ref.index].tag;
    }

    Inst::Data CIR::data_of(InstRef ref) const
    {
        assert(ref.valid() && ref.index < instructions.size() &&
               "invalid InstRef");
        return instructions[ref.index].data;
    }

    bool CIR::valid_ref(InstRef ref) const noexcept
    {
        return ref.valid() && ref.index < instructions.size();
    }

    void CIR::clear()
    {
        instructions.clear();
        source_locations.clear();
        extra.clear();
        string_bytes.clear();
        string_bytes.push_back('\0'); // restore sentinel
        source_file_id = 0;
        source_file_name_offset = 0;
    }

    // ===========================================================================
    // CIR — extra payload helpers
    // ===========================================================================
    uint32_t CIR::extra_append(uint32_t value)
    {
        if (extra.size() >= std::numeric_limits<uint32_t>::max())
        {
            throw std::length_error("CIR extra-data index limit exceeded");
        }
        const uint32_t idx = static_cast<uint32_t>(extra.size());
        extra.push_back(value);
        return idx;
    }

    uint32_t CIR::extra_append(std::initializer_list<uint32_t> values)
    {
        if (values.size() > std::numeric_limits<uint32_t>::max() - extra.size())
        {
            throw std::length_error("CIR extra-data index limit exceeded");
        }
        const uint32_t idx = static_cast<uint32_t>(extra.size());
        extra.insert(extra.end(), values.begin(), values.end());
        return idx;
    }

    uint32_t CIR::extra_append(const uint32_t *values, size_t count)
    {
        if (count > std::numeric_limits<uint32_t>::max() - extra.size())
        {
            throw std::length_error("CIR extra-data index limit exceeded");
        }
        const uint32_t idx = static_cast<uint32_t>(extra.size());
        if (count == 0)
        {
            return idx;
        }
        if (values == nullptr)
        {
            throw std::invalid_argument("CIR extra-data source is null");
        }
        extra.insert(extra.end(), values, values + count);
        return idx;
    }

    uint32_t CIR::extra_at(uint32_t idx) const
    {
        assert(idx < extra.size() && "extra index out of bounds");
        return extra[idx];
    }

    // ===========================================================================
    // CIR — string interning
    // ===========================================================================
    uint32_t CIR::intern_string(std::string_view s)
    {
        for (uint32_t start = 1; start < string_bytes.size();)
        {
            uint32_t end = start;
            while (end < string_bytes.size() && string_bytes[end] != '\0')
            {
                ++end;
            }
            if (end == string_bytes.size())
            {
                throw std::runtime_error("unterminated string in CIR string pool");
            }
            if (string_with_len(start, end - start) == s)
            {
                return start;
            }
            start = end + 1;
        }

        if (string_bytes.size() > std::numeric_limits<uint32_t>::max() ||
            s.size() >= std::numeric_limits<uint32_t>::max() - string_bytes.size())
        {
            throw std::length_error("CIR string pool size limit exceeded");
        }
        const uint32_t offset = static_cast<uint32_t>(string_bytes.size());
        string_bytes.insert(string_bytes.end(), s.begin(), s.end());
        string_bytes.push_back('\0'); // null-terminate

        return offset;
    }

    std::string_view CIR::null_terminated_string(uint32_t start) const
    {
        assert(start < string_bytes.size() && "string offset out of bounds");
        const char *begin = reinterpret_cast<const char *>(string_bytes.data() + start);
        // Guard against a missing terminator: walk until '\0' or end.
        const char *end = begin;
        const char *limit =
            reinterpret_cast<const char *>(string_bytes.data() + string_bytes.size());
        while (end < limit && *end != '\0')
        {
            ++end;
        }
        return std::string_view(begin, static_cast<size_t>(end - begin));
    }

    std::string_view CIR::string_with_len(uint32_t start, uint32_t len) const
    {
        assert(start <= string_bytes.size() &&
               len <= string_bytes.size() - start &&
               "string slice out of bounds");
        return std::string_view(
            reinterpret_cast<const char *>(string_bytes.data() + start), len);
    }

    // ===========================================================================
    // CIR — lazy source tracking
    // ===========================================================================
    void CIR::set_source_file(uint32_t file_id, std::string_view file_name)
    {
        source_file_id = file_id;
        source_file_name_offset =
            file_name.empty() ? 0 : intern_string(file_name);
    }

    std::string_view CIR::source_file_name() const
    {
        return source_file_name_offset == 0
                   ? std::string_view{}
                   : null_terminated_string(source_file_name_offset);
    }

    void CIR::set_src(uint32_t inst_index, LazySrcLoc loc)
    {
        assert(inst_index < instructions.size() &&
               "source attached to invalid index");
        source_locations[inst_index] = PackedLazySrcLoc{
            static_cast<uint8_t>(loc.tag), loc.abs};
    }

    std::optional<LazySrcLoc> CIR::get_src(uint32_t inst_index) const
    {
        if (inst_index >= source_locations.size() ||
            source_locations[inst_index].tag ==
                static_cast<uint8_t>(LazySrcLoc::Tag::Unneeded))
        {
            return std::nullopt;
        }
        const PackedLazySrcLoc &packed = source_locations[inst_index];
        LazySrcLoc loc;
        loc.tag = static_cast<LazySrcLoc::Tag>(packed.tag);
        loc.abs = packed.payload;
        return loc;
    }

    SrcLoc CIR::resolve_src(uint32_t inst_index, const Decl &decl) const
    {
        const Decl context{decl.file_id != 0 ? decl.file_id : source_file_id,
                           decl.byte_offset, decl.node_offset};
        if (auto loc = get_src(inst_index))
        {
            return resolve_lazy_src(*loc, context);
        }
        return SrcLoc{context.file_id, context.byte_offset};
    }

    // ===========================================================================
    // CIR — invariants
    // ===========================================================================
    bool CIR::invariants_hold() const noexcept
    {
        if (instructions.size() != source_locations.size())
            return false;
        if (instructions.size() > std::numeric_limits<uint32_t>::max() ||
            extra.size() > std::numeric_limits<uint32_t>::max() ||
            string_bytes.size() > std::numeric_limits<uint32_t>::max())
        {
            return false;
        }

        // String pool must always contain the sentinel byte at index 0.
        if (string_bytes.empty() || string_bytes[0] != '\0')
            return false;

        if (source_file_name_offset != 0 &&
            source_file_name_offset >= string_bytes.size())
        {
            return false;
        }
        for (const PackedLazySrcLoc &loc : source_locations)
        {
            if (loc.tag >
                static_cast<uint8_t>(LazySrcLoc::Tag::NodeOffsetBinRhs))
            {
                return false;
            }
        }
        for (const PackedInst &inst : instructions)
        {
            if (static_cast<uint8_t>(inst.tag) >
                static_cast<uint8_t>(Inst::Tag::invalid))
            {
                return false;
            }
        }
        bool source_file_name_is_string =
            source_file_name_offset == 0;
        for (size_t start = 1; start < string_bytes.size();)
        {
            if (start == source_file_name_offset)
            {
                source_file_name_is_string = true;
            }
            size_t end = start;
            while (end < string_bytes.size() && string_bytes[end] != '\0')
            {
                ++end;
            }
            if (end == string_bytes.size())
            {
                return false;
            }
            start = end + 1;
        }
        if (!source_file_name_is_string)
        {
            return false;
        }

        return true;
    }

    std::optional<CIRView>
    CIRView::open(std::span<const std::byte> bytes) noexcept
    {
        if (bytes.size() < kDiskHeaderSize ||
            bytes[0] != static_cast<std::byte>('C') ||
            bytes[1] != static_cast<std::byte>('I') ||
            bytes[2] != static_cast<std::byte>('R') ||
            bytes[3] != static_cast<std::byte>('2') ||
            std::to_integer<uint16_t>(bytes[4]) != 2 ||
            std::to_integer<uint16_t>(bytes[5]) != 0 ||
            std::to_integer<uint16_t>(bytes[6]) != kDiskHeaderSize ||
            std::to_integer<uint16_t>(bytes[7]) != 0)
        {
            return std::nullopt;
        }

        CIRView view;
        view.instruction_count_ = read_u32_le(bytes.data() + 8);
        view.extra_count_ = read_u32_le(bytes.data() + 12);
        view.string_bytes_count_ = read_u32_le(bytes.data() + 16);
        view.source_file_id_ = read_u32_le(bytes.data() + 20);
        view.source_file_name_offset_ = read_u32_le(bytes.data() + 24);
        const uint64_t payload_size = read_u64_le(bytes.data() + 28);
        if (payload_size != bytes.size() - kDiskHeaderSize ||
            view.string_bytes_count_ == 0)
        {
            return std::nullopt;
        }

        view.instructions_offset_ = kDiskHeaderSize;
        const uint64_t instruction_bytes =
            static_cast<uint64_t>(view.instruction_count_) * sizeof(PackedInst);
        const uint64_t extra_bytes =
            static_cast<uint64_t>(view.extra_count_) * sizeof(uint32_t);
        const uint64_t source_bytes =
            static_cast<uint64_t>(view.instruction_count_) *
            sizeof(PackedLazySrcLoc);
        if (instruction_bytes + extra_bytes + view.string_bytes_count_ +
                source_bytes !=
            payload_size)
        {
            return std::nullopt;
        }
        view.extra_offset_ =
            view.instructions_offset_ + static_cast<size_t>(instruction_bytes);
        view.strings_offset_ =
            view.extra_offset_ + static_cast<size_t>(extra_bytes);
        view.source_locations_offset_ =
            view.strings_offset_ + view.string_bytes_count_;
        view.bytes_ = bytes;

        if (bytes[view.strings_offset_] != std::byte{0} ||
            (view.source_file_name_offset_ != 0 &&
             !valid_string_offset(bytes, view.strings_offset_,
                                  view.string_bytes_count_,
                                  view.source_file_name_offset_)))
        {
            return std::nullopt;
        }
        for (uint32_t index = 0; index < view.instruction_count_; ++index)
        {
            const uint8_t instruction_tag = std::to_integer<uint8_t>(
                bytes[view.instructions_offset_ +
                      static_cast<size_t>(index) * sizeof(PackedInst)]);
            const uint8_t tag = std::to_integer<uint8_t>(
                bytes[view.source_locations_offset_ +
                      static_cast<size_t>(index) * sizeof(PackedLazySrcLoc)]);
            if (instruction_tag > static_cast<uint8_t>(Inst::Tag::invalid) ||
                tag > static_cast<uint8_t>(
                          LazySrcLoc::Tag::NodeOffsetBinRhs))
            {
                return std::nullopt;
            }
        }
        bool source_file_name_is_string =
            view.source_file_name_offset_ == 0;
        for (uint32_t start = 1; start < view.string_bytes_count_;)
        {
            if (start == view.source_file_name_offset_)
            {
                source_file_name_is_string = true;
            }
            uint32_t end = start;
            while (end < view.string_bytes_count_ &&
                   bytes[view.strings_offset_ + end] != std::byte{0})
            {
                ++end;
            }
            if (end == view.string_bytes_count_)
            {
                return std::nullopt;
            }
            start = end + 1;
        }
        if (!source_file_name_is_string)
        {
            return std::nullopt;
        }
        return view;
    }

    Inst::Tag CIRView::tag(InstRef ref) const
    {
        if (!ref.valid() || ref.index >= instruction_count_)
        {
            throw std::out_of_range("CIR view instruction index is invalid");
        }
        return static_cast<Inst::Tag>(std::to_integer<uint8_t>(
            bytes_[instructions_offset_ +
                   static_cast<size_t>(ref.index) * sizeof(PackedInst)]));
    }

    Inst::Data CIRView::data_of(InstRef ref) const
    {
        if (!ref.valid() || ref.index >= instruction_count_)
        {
            throw std::out_of_range("CIR view instruction index is invalid");
        }
        return read_u64_le(bytes_.data() + instructions_offset_ +
                           static_cast<size_t>(ref.index) * sizeof(PackedInst) +
                           1);
    }

    uint32_t CIRView::extra_at(uint32_t index) const
    {
        if (index >= extra_count_)
        {
            throw std::out_of_range("CIR view extra-data index is invalid");
        }
        return read_u32_le(bytes_.data() + extra_offset_ +
                           static_cast<size_t>(index) * sizeof(uint32_t));
    }

    std::string_view
    CIRView::null_terminated_string(uint32_t offset) const
    {
        if (offset >= string_bytes_count_)
        {
            throw std::out_of_range("CIR view string offset is invalid");
        }
        const char *begin = reinterpret_cast<const char *>(
            bytes_.data() + strings_offset_ + offset);
        const char *end = begin;
        const char *limit = reinterpret_cast<const char *>(
            bytes_.data() + strings_offset_ + string_bytes_count_);
        while (end < limit && *end != '\0')
        {
            ++end;
        }
        if (end == limit)
        {
            throw std::runtime_error("CIR view string is not terminated");
        }
        return std::string_view(begin, static_cast<size_t>(end - begin));
    }

    std::optional<LazySrcLoc> CIRView::get_src(uint32_t instruction_index) const
    {
        if (instruction_index >= instruction_count_)
        {
            return std::nullopt;
        }
        const size_t offset =
            source_locations_offset_ +
            static_cast<size_t>(instruction_index) * sizeof(PackedLazySrcLoc);
        const uint8_t tag = std::to_integer<uint8_t>(bytes_[offset]);
        if (tag == static_cast<uint8_t>(LazySrcLoc::Tag::Unneeded))
        {
            return std::nullopt;
        }
        LazySrcLoc loc;
        loc.tag = static_cast<LazySrcLoc::Tag>(tag);
        loc.abs = read_u32_le(bytes_.data() + offset + 1);
        return loc;
    }

} // namespace cora::cir