#include <Cora/AIR/AIR.h>
#include <Cora/AIR/Liveness.h>

namespace cora::air
{

    Air::Air()
    {
        string_bytes.push_back('\0'); // sentinel
    }

    InstRef Air::push(Inst::Tag tag, Inst::Data d)
    {
        const uint32_t idx = static_cast<uint32_t>(tags.size());
        tags.push_back(tag);
        data.push_back(d);
        return InstRef::make(idx);
    }

    Inst::Tag Air::tag_of(InstRef ref) const
    {
        assert(ref.valid() && ref.index < tags.size());
        return tags[ref.index];
    }

    Inst::Data Air::data_of(InstRef ref) const
    {
        assert(ref.valid() && ref.index < data.size());
        return data[ref.index];
    }

    bool Air::valid_ref(InstRef ref) const noexcept
    {
        return ref.valid() && ref.index < tags.size();
    }

    uint32_t Air::extra_append(uint32_t v)
    {
        uint32_t idx = static_cast<uint32_t>(extra.size());
        extra.push_back(v);
        return idx;
    }

    uint32_t Air::extra_append(const uint32_t *v, size_t n)
    {
        uint32_t idx = static_cast<uint32_t>(extra.size());
        extra.insert(extra.end(), v, v + n);
        return idx;
    }

    uint32_t Air::extra_at(uint32_t idx) const
    {
        assert(idx < extra.size());
        return extra[idx];
    }

    uint32_t Air::begin_block()
    {
        uint32_t id = static_cast<uint32_t>(blocks.size());
        Block b;
        b.first_inst = static_cast<uint32_t>(tags.size());
        blocks.push_back(b);
        return id;
    }

    void Air::end_block(uint32_t block_id, TerminatorKind term,
                        std::initializer_list<uint32_t> term_payload)
    {
        assert(block_id < blocks.size());
        Block &b = blocks[block_id];
        b.inst_count = static_cast<uint32_t>(tags.size()) - b.first_inst;
        b.term = term;
        b.term_extra = extra_append(term_payload.begin(),
                                    term_payload.size());
    }

    uint32_t Air::intern_string(std::string_view s)
    {
        if (s.empty())
            return 0;
        auto it = string_table.find(s);
        if (it != string_table.end())
            return it->second;

        uint32_t off = static_cast<uint32_t>(string_bytes.size());
        string_bytes.insert(string_bytes.end(), s.begin(), s.end());
        string_bytes.push_back('\0');
        string_table.emplace(
            std::string_view(reinterpret_cast<const char *>(string_bytes.data() + off),
                             s.size()),
            off);
        return off;
    }

    std::string_view Air::null_terminated_string(uint32_t start) const
    {
        assert(start < string_bytes.size());
        const char *begin = reinterpret_cast<const char *>(string_bytes.data() + start);
        const char *limit = reinterpret_cast<const char *>(string_bytes.data() + string_bytes.size());
        const char *end = begin;
        while (end < limit && *end != '\0')
            ++end;
        return std::string_view(begin, static_cast<size_t>(end - begin));
    }

    bool Air::invariants_hold() const noexcept
    {
        if (tags.size() != data.size())
            return false;
        if (string_bytes.empty() || string_bytes[0] != '\0')
            return false;
        for (const auto &b : blocks)
        {
            if (b.first_inst + b.inst_count > tags.size())
                return false;
            if (b.term_extra > extra.size())
                return false;
        }
        return true;
    }

    void Air::clear() noexcept
    {
        tags.clear();
        data.clear();
        extra.clear();
        blocks.clear();
        types.clear();
        string_bytes.clear();
        string_bytes.push_back('\0');
        string_table.clear();
        liveness.reset();
    }

} // namespace cora::air