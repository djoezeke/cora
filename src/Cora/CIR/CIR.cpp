#include <cora/CIR/CIR.h>

#include <array>

namespace cora::cir {

// ===========================================================================
// Inst::tag_name
// ===========================================================================
const char* Inst::tag_name(Tag tag) noexcept {
    switch (tag) {
        case Tag::int_literal:    return "int_literal";
        case Tag::float_literal:  return "float_literal";
        case Tag::string_literal: return "string_literal";

        case Tag::add:      return "add";
        case Tag::sub:      return "sub";
        case Tag::mul:      return "mul";
        case Tag::div:      return "div";
        case Tag::mod:      return "mod";
        case Tag::bit_and:  return "bit_and";
        case Tag::bit_or:   return "bit_or";
        case Tag::bit_xor:  return "bit_xor";
        case Tag::shl:      return "shl";
        case Tag::shr:      return "shr";
        case Tag::eq:       return "eq";
        case Tag::neq:      return "neq";
        case Tag::lt:       return "lt";
        case Tag::lte:      return "lte";
        case Tag::gt:       return "gt";
        case Tag::gte:      return "gte";

        case Tag::block:    return "block";
        case Tag::loop:     return "loop";
        case Tag::br:       return "br";
        case Tag::condbr:   return "condbr";
        case Tag::ret:      return "ret";
        case Tag::call:     return "call";

        case Tag::param:    return "param";
        case Tag::cast:     return "cast";

        case Tag::invalid:  return "invalid";
    }
    return "unknown";
}

// ===========================================================================
// resolve_lazy_src
// ===========================================================================
SrcLoc resolve_lazy_src(LazySrcLoc lazy, const Decl& decl) noexcept {
    switch (lazy.tag) {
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
CIR::CIR() {
    // Reserve index 0 as "no string" sentinel.
    string_bytes.push_back('\0');
}

// ===========================================================================
// CIR — instruction emission
// ===========================================================================
InstRef CIR::push(Inst::Tag tag, Inst::Data d) {
    const uint32_t idx = static_cast<uint32_t>(tags.size());
    tags.push_back(tag);
    data.push_back(d);
    return InstRef::make(idx);
}

InstRef CIR::push_with_src(Inst::Tag tag, Inst::Data d, LazySrcLoc src) {
    InstRef ref = push(tag, d);
    set_src(ref.index, src);
    return ref;
}

// ===========================================================================
// CIR — accessors
// ===========================================================================
Inst::Tag CIR::tag(InstRef ref) const {
    assert(ref.valid() && ref.index < tags.size() && "invalid InstRef");
    return tags[ref.index];
}

Inst::Data CIR::data_of(InstRef ref) const {
    assert(ref.valid() && ref.index < data.size() && "invalid InstRef");
    return data[ref.index];
}

bool CIR::valid_ref(InstRef ref) const noexcept {
    return ref.valid() && ref.index < tags.size();
}

void CIR::clear() noexcept {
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
uint32_t CIR::extra_append(uint32_t value) {
    const uint32_t idx = static_cast<uint32_t>(extra.size());
    extra.push_back(value);
    return idx;
}

uint32_t CIR::extra_append(std::initializer_list<uint32_t> values) {
    const uint32_t idx = static_cast<uint32_t>(extra.size());
    extra.insert(extra.end(), values.begin(), values.end());
    return idx;
}

uint32_t CIR::extra_append(const uint32_t* values, size_t count) {
    const uint32_t idx = static_cast<uint32_t>(extra.size());
    extra.insert(extra.end(), values, values + count);
    return idx;
}

uint32_t CIR::extra_at(uint32_t idx) const {
    assert(idx < extra.size() && "extra index out of bounds");
    return extra[idx];
}

// ===========================================================================
// CIR — string interning
// ===========================================================================
uint32_t CIR::intern_string(std::string_view s) {
    // Fast path: already interned.
    auto it = string_table.find(s);
    if (it != string_table.end()) {
        return it->second;
    }

    // Empty strings resolve to the reserved sentinel at offset 0.
    if (s.empty()) {
        return 0;
    }

    const uint32_t offset = static_cast<uint32_t>(string_bytes.size());
    string_bytes.insert(string_bytes.end(), s.begin(), s.end());
    string_bytes.push_back('\0'); // null-terminate

    // Insert a view pointing into the now-stable `string_bytes` buffer.
    // (string_view keeps a pointer + length, so reallocation of `string_bytes`
    //  after this insertion is a hazard — callers must not hold a view across
    //  future interning calls unless the underlying storage is stable.)
    string_table.emplace(
        std::string_view(
            reinterpret_cast<const char*>(string_bytes.data() + offset),
            s.size()),
        offset);

    return offset;
}

std::string_view CIR::null_terminated_string(uint32_t start) const {
    assert(start < string_bytes.size() && "string offset out of bounds");
    const char* begin = reinterpret_cast<const char*>(string_bytes.data() + start);
    // Guard against a missing terminator: walk until '\0' or end.
    const char* end = begin;
    const char* limit =
        reinterpret_cast<const char*>(string_bytes.data() + string_bytes.size());
    while (end < limit && *end != '\0') {
        ++end;
    }
    return std::string_view(begin, static_cast<size_t>(end - begin));
}

std::string_view CIR::string_with_len(uint32_t start, uint32_t len) const {
    assert(start + len <= string_bytes.size() && "string slice out of bounds");
    return std::string_view(
        reinterpret_cast<const char*>(string_bytes.data() + start), len);
}

// ===========================================================================
// CIR — lazy source tracking
// ===========================================================================
void CIR::set_src(uint32_t inst_index, LazySrcLoc loc) {
    assert(inst_index < tags.size() && "source attached to invalid index");
    if (loc.tag == LazySrcLoc::Tag::Unneeded) {
        // Structural instructions store nothing.
        auto it = lazy_src_locs.find(inst_index);
        if (it != lazy_src_locs.end()) {
            lazy_src_locs.erase(it);
        }
        return;
    }
    lazy_src_locs[inst_index] = loc;
}

std::optional<LazySrcLoc> CIR::get_src(uint32_t inst_index) const {
    auto it = lazy_src_locs.find(inst_index);
    if (it == lazy_src_locs.end()) {
        return std::nullopt;
    }
    return it->second;
}

SrcLoc CIR::resolve_src(uint32_t inst_index, const Decl& decl) const {
    if (auto loc = get_src(inst_index)) {
        return resolve_lazy_src(*loc, decl);
    }
    return SrcLoc{decl.file_id, decl.byte_offset};
}

// ===========================================================================
// CIR — invariants
// ===========================================================================
bool CIR::invariants_hold() const noexcept {
    // SoA arrays must stay in lock-step.
    if (tags.size() != data.size()) return false;

    // String pool must always contain the sentinel byte at index 0.
    if (string_bytes.empty() || string_bytes[0] != '\0') return false;

    // Every LazySrcLoc entry must point at a valid instruction.
    for (const auto& [idx, _] : lazy_src_locs) {
        if (idx >= tags.size()) return false;
    }

    return true;
}

} // namespace cora::cir