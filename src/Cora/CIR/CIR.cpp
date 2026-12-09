#include <Cora/CIR/CIR.h>

#include <array>
#include <functional>
#include <limits>
#include <stdexcept>

namespace cora::cir
{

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
        if (tags.size() >= std::numeric_limits<uint32_t>::max())
        {
            throw std::length_error("CIR instruction index limit exceeded");
        }
        const uint32_t idx = static_cast<uint32_t>(tags.size());
        tags.push_back(tag);
        data.push_back(d);
        return InstRef::make(idx);
    }

    InstRef CIR::push_with_src(Inst::Tag tag, Inst::Data d, LazySrcLoc src)
    {
        InstRef ref = push(tag, d);
        set_src(ref.index, src);
        return ref;
    }

    // ===========================================================================
    // CIR — accessors
    // ===========================================================================
    Inst::Tag CIR::tag(InstRef ref) const
    {
        assert(ref.valid() && ref.index < tags.size() && "invalid InstRef");
        return tags[ref.index];
    }

    Inst::Data CIR::data_of(InstRef ref) const
    {
        assert(ref.valid() && ref.index < data.size() && "invalid InstRef");
        return data[ref.index];
    }

    bool CIR::valid_ref(InstRef ref) const noexcept
    {
        return ref.valid() && ref.index < tags.size();
    }

    void CIR::clear()
    {
        tags.clear();
        data.clear();
        extra.clear();
        string_bytes.clear();
        string_bytes.push_back('\0'); // restore sentinel
        string_table.clear();
        lazy_src_locs.clear();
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
        const std::size_t hash = std::hash<std::string_view>{}(s);
        auto it = string_table.find(hash);
        if (it != string_table.end())
        {
            for (uint32_t offset : it->second)
            {
                if (null_terminated_string(offset) == s)
                {
                    return offset;
                }
            }
        }

        if (string_bytes.size() > std::numeric_limits<uint32_t>::max() ||
            s.size() >= std::numeric_limits<uint32_t>::max() - string_bytes.size())
        {
            throw std::length_error("CIR string pool size limit exceeded");
        }
        const uint32_t offset = static_cast<uint32_t>(string_bytes.size());
        string_bytes.insert(string_bytes.end(), s.begin(), s.end());
        string_bytes.push_back('\0'); // null-terminate

        string_table[hash].push_back(offset);
        return offset;
    }

    void CIR::rebuild_string_table()
    {
        string_table.clear();
        if (string_bytes.empty() || string_bytes.front() != '\0')
        {
            throw std::runtime_error("invalid CIR string pool sentinel");
        }
        if (string_bytes.size() > std::numeric_limits<uint32_t>::max())
        {
            throw std::runtime_error("CIR string pool exceeds its offset limit");
        }

        uint32_t start = 1;
        while (start < string_bytes.size())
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
            const std::string_view value(
                reinterpret_cast<const char *>(string_bytes.data() + start),
                end - start);
            string_table[std::hash<std::string_view>{}(value)].push_back(start);
            start = end + 1;
        }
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
    void CIR::set_src(uint32_t inst_index, LazySrcLoc loc)
    {
        assert(inst_index < tags.size() && "source attached to invalid index");
        if (loc.tag == LazySrcLoc::Tag::Unneeded)
        {
            // Structural instructions store nothing.
            auto it = lazy_src_locs.find(inst_index);
            if (it != lazy_src_locs.end())
            {
                lazy_src_locs.erase(it);
            }
            return;
        }
        lazy_src_locs[inst_index] = loc;
    }

    std::optional<LazySrcLoc> CIR::get_src(uint32_t inst_index) const
    {
        auto it = lazy_src_locs.find(inst_index);
        if (it == lazy_src_locs.end())
        {
            return std::nullopt;
        }
        return it->second;
    }

    SrcLoc CIR::resolve_src(uint32_t inst_index, const Decl &decl) const
    {
        if (auto loc = get_src(inst_index))
        {
            return resolve_lazy_src(*loc, decl);
        }
        return SrcLoc{decl.file_id, decl.byte_offset};
    }

    // ===========================================================================
    // CIR — invariants
    // ===========================================================================
    bool CIR::invariants_hold() const noexcept
    {
        // SoA arrays must stay in lock-step.
        if (tags.size() != data.size())
            return false;

        // String pool must always contain the sentinel byte at index 0.
        if (string_bytes.empty() || string_bytes[0] != '\0')
            return false;

        // Every LazySrcLoc entry must point at a valid instruction.
        for (const auto &[idx, _] : lazy_src_locs)
        {
            if (idx >= tags.size())
                return false;
        }

        for (const auto &[_, offsets] : string_table)
        {
            for (uint32_t offset : offsets)
            {
                if (offset == 0 || offset >= string_bytes.size())
                    return false;
            }
        }

        return true;
    }

} // namespace cora::cir