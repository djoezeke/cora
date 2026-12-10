/**
 * @file CIR.cpp
 * @brief Implements instruction emission, string/type interning, lazy source
 *        resolution, CFG validation, and the borrowed `CIRView` decoder.
 *
 * The implementation keeps the nine-byte instruction layout contiguous and
 * stores variable-length data in parallel tables. Serialized images are
 * decoded explicitly in little-endian order so the borrowed view is
 * independent of host alignment and endianness.
 */

#include <Cora/CIR/CIR.h>

#include <limits>
#include <functional>
#include <stdexcept>
#include <string>
#include <unordered_set>

namespace cora::cir
{
    namespace
    {
        /// Size in bytes of the fixed serialized image header.
        constexpr size_t kDiskHeaderSize = 36;

        /**
         * @brief Decodes a 32-bit little-endian word.
         *
         * @param[in] bytes Pointer to four encoded bytes.
         * @return Decoded host-order value.
         */
        uint32_t read_u32_le(const std::byte *bytes) noexcept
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

        /**
         * @brief Returns true when `offset` starts a null-terminated string
         *        inside the serialized string section.
         *
         * @param[in] bytes Complete serialized image.
         * @param[in] strings_offset Byte offset of the string section.
         * @param[in] strings_size Size of the string section in bytes.
         * @param[in] offset Candidate offset within the string section.
         * @return True when the offset is in range and terminates before the
         *         section ends.
         */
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
        case Tag::symbol_ref:
            return "symbol_ref";
        case Tag::len:
            return "len";
        case Tag::cast:
            return "cast";
        case Tag::struct_type:
            return "struct_type";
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

        TypeInfo invalid;
        invalid.kind = TypeKind::Invalid;
        invalid.display = "invalid";
        type_table.push_back(std::move(invalid));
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
        value_info.push_back(ValueInfo{});
        block_info.push_back(BlockInfo{});
        return InstRef::make(idx);
    }

    InstRef CIR::push_with_src(Inst::Tag tag, Inst::Data d, LazySrcLoc src)
    {
        InstRef ref = push(tag, d);
        set_src(ref.index, src);
        return ref;
    }

    void CIR::patch(InstRef ref, Inst::Tag tag, Inst::Data d)
    {
        if (!valid_ref(ref))
        {
            throw std::out_of_range("cannot patch an invalid CIR instruction");
        }
        instructions[ref.index] = PackedInst{tag, d};
    }

    void CIR::patch_with_src(InstRef ref, Inst::Tag tag, Inst::Data d,
                             LazySrcLoc src)
    {
        patch(ref, tag, d);
        set_src(ref.index, src);
    }

    void CIR::reserve(size_t instruction_count, size_t extra_count,
                      size_t string_bytes_count)
    {
        instructions.reserve(instruction_count);
        source_locations.reserve(instruction_count);
        value_info.reserve(instruction_count);
        block_info.reserve(instruction_count);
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
        value_info.clear();
        block_info.clear();
        extra.clear();
        string_bytes.clear();
        string_bytes.push_back('\0'); // restore sentinel
        type_table.clear();
        TypeInfo invalid;
        invalid.kind = TypeKind::Invalid;
        invalid.display = "invalid";
        type_table.push_back(std::move(invalid));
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
    // CIR — typing
    // ===========================================================================
    uint32_t CIR::intern_type(const TypeInfo &info)
    {
        for (std::size_t index = 1; index < type_table.size(); ++index)
        {
            if (type_table[index] == info)
            {
                return static_cast<uint32_t>(index);
            }
        }
        if (type_table.size() >= std::numeric_limits<uint32_t>::max())
        {
            throw std::length_error("CIR type table limit exceeded");
        }
        TypeInfo stored = info;
        if (stored.display.empty())
        {
            stored.display = "type#" + std::to_string(type_table.size());
        }
        type_table.push_back(std::move(stored));
        return static_cast<uint32_t>(type_table.size() - 1);
    }

    uint32_t CIR::intern_type(std::string_view spelling)
    {
        auto trim = [](std::string_view text) -> std::string_view
        {
            while (!text.empty() && (text.front() == ' ' || text.front() == '\t'))
            {
                text.remove_prefix(1);
            }
            while (!text.empty() && (text.back() == ' ' || text.back() == '\t'))
            {
                text.remove_suffix(1);
            }
            return text;
        };
        auto starts_with = [](std::string_view text, std::string_view prefix)
        {
            return text.size() >= prefix.size() &&
                   text.substr(0, prefix.size()) == prefix;
        };
        auto parse_unsigned = [](std::string_view text, uint64_t &value)
        {
            if (text.empty())
            {
                return false;
            }
            uint64_t result = 0;
            for (char ch : text)
            {
                if (ch < '0' || ch > '9')
                {
                    return false;
                }
                result = result * 10 + static_cast<uint64_t>(ch - '0');
            }
            value = result;
            return true;
        };

        std::function<uint32_t(std::string_view)> parse =
            [&](std::string_view text) -> uint32_t
        {
            text = trim(text);
            TypeInfo info;
            if (text.empty() || text == "invalid")
            {
                info.kind = TypeKind::Invalid;
                info.display = "invalid";
                return intern_type(info);
            }
            if (text == "any" || text == "unknown" || text == "_")
            {
                info.kind = TypeKind::Unknown;
                info.display = "unknown";
                return intern_type(info);
            }
            if (text == "void")
            {
                info.kind = TypeKind::Void;
                info.display = "void";
                return intern_type(info);
            }
            if (text == "bool")
            {
                info.kind = TypeKind::Bool;
                info.display = "bool";
                return intern_type(info);
            }
            if (text == "char")
            {
                info.kind = TypeKind::Char;
                info.bit_width = 32;
                info.display = "char";
                return intern_type(info);
            }
            if (text == "string" || text == "str")
            {
                info.kind = TypeKind::String;
                info.display = "string";
                return intern_type(info);
            }
            if (text == "null")
            {
                info.kind = TypeKind::Null;
                info.display = "null";
                return intern_type(info);
            }
            if (text.front() == '*' || text.front() == '&')
            {
                const uint32_t element = parse(text.substr(1));
                info.kind = TypeKind::Pointer;
                info.element = element;
                info.display = "*" + type_table[element].display;
                return intern_type(info);
            }
            if (text.front() == '[' && text.back() == ']')
            {
                const std::string_view inner = text.substr(1, text.size() - 2);
                const std::size_t semicolon = inner.find(';');
                if (semicolon == std::string_view::npos)
                {
                    const uint32_t element = parse(inner);
                    info.kind = TypeKind::Slice;
                    info.element = element;
                    info.display = "[]" + type_table[element].display;
                    return intern_type(info);
                }
                const uint32_t element = parse(inner.substr(0, semicolon));
                uint64_t length = 0;
                (void)parse_unsigned(trim(inner.substr(semicolon + 1)), length);
                info.kind = TypeKind::Array;
                info.element = element;
                info.length = length;
                info.display = "[" + type_table[element].display + "; " +
                               std::to_string(length) + "]";
                return intern_type(info);
            }
            if (starts_with(text, "fn(") || starts_with(text, "func("))
            {
                const std::size_t open = text.find('(');
                const std::size_t close = text.rfind(')');
                if (close == std::string_view::npos || close < open)
                {
                    info.kind = TypeKind::Unknown;
                    info.display = "unknown";
                    return intern_type(info);
                }
                const std::string_view params =
                    text.substr(open + 1, close - open - 1);
                std::size_t start = 0;
                int depth = 0;
                for (std::size_t index = 0; index <= params.size(); ++index)
                {
                    const bool at_end = index == params.size();
                    const char ch = at_end ? ',' : params[index];
                    if (ch == '(' || ch == '[' || ch == '{')
                    {
                        ++depth;
                    }
                    else if (ch == ')' || ch == ']' || ch == '}')
                    {
                        --depth;
                    }
                    if (ch == ',' && depth == 0)
                    {
                        const std::string_view part =
                            trim(params.substr(start, index - start));
                        if (!part.empty())
                        {
                            info.params.push_back(parse(part));
                        }
                        start = index + 1;
                    }
                }
                const std::string_view tail = trim(text.substr(close + 1));
                info.kind = TypeKind::Function;
                if (starts_with(tail, "->"))
                {
                    info.result = parse(trim(tail.substr(2)));
                }
                info.display = "fn(";
                for (std::size_t index = 0; index < info.params.size(); ++index)
                {
                    if (index != 0)
                    {
                        info.display += ", ";
                    }
                    info.display += type_table[info.params[index]].display;
                }
                info.display += ')';
                if (info.result != 0)
                {
                    info.display += " -> " + type_table[info.result].display;
                }
                return intern_type(info);
            }
            if ((text.front() == 'i' || text.front() == 'u') && text.size() > 1)
            {
                uint64_t width = 0;
                if (parse_unsigned(text.substr(1), width) && width > 0 &&
                    width <= 4096)
                {
                    info.kind = text.front() == 'i' ? TypeKind::Int
                                                    : TypeKind::UInt;
                    info.bit_width = static_cast<uint16_t>(width);
                    info.is_signed = text.front() == 'i';
                    info.display.assign(text);
                    return intern_type(info);
                }
            }
            if (text == "isize" || text == "usize")
            {
                info.kind = text.front() == 'i' ? TypeKind::Int : TypeKind::UInt;
                info.bit_width = 64;
                info.is_signed = text.front() == 'i';
                info.display.assign(text);
                return intern_type(info);
            }
            if (text.front() == 'f' && text.size() > 1)
            {
                uint64_t width = 0;
                if (parse_unsigned(text.substr(1), width) && width > 0 &&
                    width <= 4096)
                {
                    info.kind = TypeKind::Float;
                    info.bit_width = static_cast<uint16_t>(width);
                    info.display.assign(text);
                    return intern_type(info);
                }
            }
            info.kind = TypeKind::Struct;
            info.display.assign(text);
            return intern_type(info);
        };

        return parse(spelling);
    }

    const TypeInfo &CIR::type_info(uint32_t id) const
    {
        if (id >= type_table.size())
        {
            return type_table[0];
        }
        return type_table[id];
    }

    std::string_view CIR::type_display(uint32_t id) const
    {
        return type_info(id).display;
    }

    void CIR::set_value_info(InstRef ref, ValueInfo info)
    {
        if (!valid_ref(ref))
        {
            throw std::out_of_range("cannot type an invalid CIR instruction");
        }
        if (value_info.size() != instructions.size())
        {
            value_info.resize(instructions.size());
        }
        value_info[ref.index] = info;
    }

    ValueInfo CIR::value_info_of(InstRef ref) const
    {
        if (!valid_ref(ref) || ref.index >= value_info.size())
        {
            return {};
        }
        return value_info[ref.index];
    }

    void CIR::set_block_info(InstRef ref, BlockInfo info)
    {
        if (!valid_ref(ref))
        {
            throw std::out_of_range("cannot attach CFG metadata to an invalid instruction");
        }
        if (block_info.size() != instructions.size())
        {
            block_info.resize(instructions.size());
        }
        block_info[ref.index] = std::move(info);
    }

    const BlockInfo *CIR::block_info_of(InstRef ref) const
    {
        if (!valid_ref(ref) || ref.index >= block_info.size())
        {
            return nullptr;
        }
        return &block_info[ref.index];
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
        if (!value_info.empty() && value_info.size() != instructions.size())
            return false;
        if (!block_info.empty() && block_info.size() != instructions.size())
            return false;
        if (type_table.empty() || type_table[0].kind != TypeKind::Invalid)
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

        for (const ValueInfo &info : value_info)
        {
            if (info.type >= type_table.size())
            {
                return false;
            }
        }
        for (const TypeInfo &info : type_table)
        {
            if (info.element >= type_table.size() ||
                info.result >= type_table.size())
            {
                return false;
            }
            for (uint32_t param : info.params)
            {
                if (param >= type_table.size())
                {
                    return false;
                }
            }
            for (const FieldInfo &field : info.fields)
            {
                if (field.type >= type_table.size())
                {
                    return false;
                }
            }
        }
        for (const BlockInfo &info : block_info)
        {
            for (uint32_t argument : info.arguments)
            {
                if (argument >= instructions.size())
                {
                    return false;
                }
            }
            for (uint32_t successor : info.successors)
            {
                if (successor >= instructions.size())
                {
                    return false;
                }
            }
        }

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

    // ===========================================================================
    // CIR — CFG validation
    // ===========================================================================
    bool CIR::validate_cfg(std::string *error) const
    {
        auto fail = [&](std::string message) -> bool
        {
            if (error != nullptr)
            {
                *error = std::move(message);
            }
            return false;
        };

        if (!invariants_hold())
        {
            return fail("CIR storage invariants are not satisfied");
        }

        std::unordered_set<uint32_t> block_refs;
        std::unordered_set<uint32_t> function_refs;
        for (std::size_t index = 0; index < instructions.size(); ++index)
        {
            switch (instructions[index].tag)
            {
            case Inst::Tag::block:
            case Inst::Tag::loop:
                block_refs.insert(static_cast<uint32_t>(index));
                break;
            case Inst::Tag::function:
                function_refs.insert(static_cast<uint32_t>(index));
                break;
            default:
                break;
            }
        }

        auto body_range = [&](std::size_t index, uint32_t &start,
                              uint32_t &count)
        {
            const uint64_t data = instructions[index].data;
            start = static_cast<uint32_t>(data);
            count = static_cast<uint32_t>(data >> 32);
            return start <= extra.size() && count <= extra.size() - start;
        };

        std::unordered_set<uint32_t> visited;
        std::unordered_set<uint32_t> reachable;
        std::unordered_set<uint32_t> active;

        std::function<bool(uint32_t)> visit_block = [&](uint32_t index) -> bool
        {
            if (index >= instructions.size())
            {
                return fail("CFG edge points outside the instruction stream");
            }
            const Inst::Tag tag = instructions[index].tag;
            if (tag != Inst::Tag::block && tag != Inst::Tag::loop)
            {
                return fail("CFG edge targets an instruction that is not a block");
            }
            reachable.insert(index);
            if (visited.count(index) != 0)
            {
                return true;
            }
            if (active.count(index) != 0)
            {
                return true; // back edge
            }
            active.insert(index);
            visited.insert(index);

            uint32_t start = 0;
            uint32_t count = 0;
            if (!body_range(index, start, count))
            {
                return fail("block body payload is invalid");
            }

            bool has_terminator = false;
            for (uint32_t item = 0; item < count; ++item)
            {
                const uint32_t child_index = extra[start + item];
                if (child_index >= instructions.size())
                {
                    return fail("block contains an invalid instruction reference");
                }
                reachable.insert(child_index);
                const Inst::Tag child = instructions[child_index].tag;
                if (child == Inst::Tag::condbr)
                {
                    has_terminator = true;
                    const uint32_t child_start =
                        static_cast<uint32_t>(instructions[child_index].data);
                    if (child_start > extra.size() ||
                        extra.size() - child_start < 3)
                    {
                        return fail("conditional branch payload is invalid");
                    }
                    if (!visit_block(extra[child_start + 1]) ||
                        !visit_block(extra[child_start + 2]))
                    {
                        return false;
                    }
                }
                else if (child == Inst::Tag::br)
                {
                    has_terminator = true;
                    const uint32_t target =
                        static_cast<uint32_t>(instructions[child_index].data);
                    if (!visit_block(target))
                    {
                        return false;
                    }
                }
                else if (child == Inst::Tag::ret)
                {
                    has_terminator = true;
                }
                else if (child == Inst::Tag::block ||
                         child == Inst::Tag::loop)
                {
                    if (!visit_block(child_index))
                    {
                        return false;
                    }
                }
                else if (child == Inst::Tag::function)
                {
                    return fail("function instructions cannot be nested in blocks");
                }
            }

            if (tag == Inst::Tag::loop && !has_terminator)
            {
                return fail("loop block has no terminator");
            }
            active.erase(index);
            return true;
        };

        for (uint32_t function_index : function_refs)
        {
            const uint64_t data = instructions[function_index].data;
            const uint32_t start = static_cast<uint32_t>(data);
            const uint32_t param_count = static_cast<uint32_t>(data >> 32);
            if (start > extra.size() || extra.size() - start < 3)
            {
                return fail("function payload is invalid");
            }
            const uint32_t body = extra[start + 2];
            if (!visit_block(body))
            {
                return false;
            }
            if (param_count > extra.size() - start - 3)
            {
                return fail("function parameter payload is invalid");
            }
        }

        for (uint32_t block : block_refs)
        {
            if (visited.count(block) == 0)
            {
                return fail("block " + std::to_string(block) +
                            " is not reachable from any function");
            }
        }
        for (std::size_t index = 0; index < instructions.size(); ++index)
        {
            if (instructions[index].tag == Inst::Tag::ret &&
                reachable.count(static_cast<uint32_t>(index)) == 0)
            {
                return fail("return instruction " + std::to_string(index) +
                            " is outside a function");
            }
        }

        if (error != nullptr)
        {
            error->clear();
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
        const uint64_t base_payload =
            instruction_bytes + extra_bytes + view.string_bytes_count_ +
            source_bytes;
        if (base_payload > payload_size)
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

        const uint64_t trailing_size = payload_size - base_payload;
        if (trailing_size != 0)
        {
            // Optional typed-CIR section: magic, version, counts, payload.
            const size_t trailing_offset =
                view.source_locations_offset_ + static_cast<size_t>(source_bytes);
            if (trailing_size < 20)
            {
                return std::nullopt;
            }
            const uint32_t magic =
                read_u32_le(bytes.data() + trailing_offset);
            const uint32_t version =
                read_u32_le(bytes.data() + trailing_offset + 4);
            if (magic != 0x45505954u || version != 1u)
            {
                return std::nullopt;
            }
            view.has_type_info_ = true;
        }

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