// ============================================================================
// Cora CIR — Compiler Intermediate Representation
// ============================================================================
// Redesigned to mirror Zig's ZIR:
//   1. Structure-of-Arrays (SoA) instruction storage.
//   2. Fixed 9-byte logical instructions (1B tag + 8B data).
//   3. String interning via a flat `string_bytes` pool + 32-bit offsets.
//   4. Lazy source tracking via `LazySrcLoc` in a sparse side-table.
// ============================================================================
#ifndef CORA_CIR_CIR_H
#define CORA_CIR_CIR_H

#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace cora::cir
{

    // ---------------------------------------------------------------------------
    // Forward declarations
    // ---------------------------------------------------------------------------
    class CIR;

    // ---------------------------------------------------------------------------
    // Instruction reference — a stable index into the SoA arrays.
    // ---------------------------------------------------------------------------
    struct InstRef
    {
        uint32_t index = UINT32_MAX;

        constexpr bool valid() const noexcept { return index != UINT32_MAX; }
        constexpr explicit operator bool() const noexcept { return valid(); }
        constexpr bool operator==(const InstRef &o) const noexcept { return index == o.index; }
        constexpr bool operator!=(const InstRef &o) const noexcept { return index != o.index; }

        static constexpr InstRef make(uint32_t i) noexcept { return InstRef{i}; }
        static constexpr InstRef invalid() noexcept { return InstRef{}; }
    };

    // ---------------------------------------------------------------------------
    // Instruction tag + payload (Zig ZIR: 1-byte tag + 8-byte data)
    // ---------------------------------------------------------------------------
    struct Inst
    {
        enum class Tag : uint8_t
        {
            int_literal,
            float_literal,
            string_literal,
            bool_literal,
            char_literal,
            null_literal,

            add,
            sub,
            mul,
            div,
            mod,
            bit_and,
            bit_or,
            bit_xor,
            shl,
            shr,
            eq,
            neq,
            lt,
            lte,
            gt,
            gte,
            and_,
            or_,
            neg,
            not_,
            bit_not,

            function,
            symbol,
            param,
            alloca,
            store,
            load,
            aggregate_init,
            field_access,
            index,
            addr_of,
            deref,
            call,
            ret,
            block,
            loop,
            br,
            condbr,
            invalid,
        };

        using Data = uint64_t; // 8 bytes exactly, matching ZIR's `Data`

        static const char *tag_name(Tag tag) noexcept;
    };

    // ---------------------------------------------------------------------------
    // Source-location tracking (mirrors Zig's LazySrcLoc / SrcLoc)
    // ---------------------------------------------------------------------------

    // A fully-resolved source location — produced on demand from a LazySrcLoc.
    struct SrcLoc
    {
        uint32_t file_id = 0;
        uint32_t byte_offset = 0;

        bool is_valid() const noexcept { return file_id != 0; }
    };

    // Owning declaration context — required to resolve Decl-relative LazySrcLoc.
    struct Decl
    {
        uint32_t file_id = 0;
        uint32_t byte_offset = 0; // base byte offset of the declaration
        uint32_t node_offset = 0; // base AST node offset of the declaration
    };

    // Lazy source location — compact tagged union (≤ 5 bytes).
    // Most instructions store Tag::Unneeded (nothing at all, via sparse map).
    struct LazySrcLoc
    {
        enum class Tag : uint8_t
        {
            Unneeded,
            EntireFile,
            ByteAbs,
            TokenAbs,
            NodeAbs,
            ByteOffset,
            TokenOffset,
            NodeOffset,
            NodeOffsetBinLhs,
            NodeOffsetBinRhs,
        };

        Tag tag = Tag::Unneeded;

        union
        {
            uint32_t abs = 0;    // ByteAbs, TokenAbs, NodeAbs
            uint32_t offset;     // ByteOffset, TokenOffset
            int32_t node_offset; // NodeOffset, NodeOffsetBinLhs/Rhs
        };

        // Convenience factories ------------------------------------------------
        static LazySrcLoc unneeded() noexcept { return LazySrcLoc{Tag::Unneeded, {0}}; }
        static LazySrcLoc entire_file() noexcept { return LazySrcLoc{Tag::EntireFile, {0}}; }
        static LazySrcLoc byte_abs(uint32_t b) noexcept
        {
            LazySrcLoc l;
            l.tag = Tag::ByteAbs;
            l.abs = b;
            return l;
        }
        static LazySrcLoc token_abs(uint32_t t) noexcept
        {
            LazySrcLoc l;
            l.tag = Tag::TokenAbs;
            l.abs = t;
            return l;
        }
        static LazySrcLoc node_abs(uint32_t n) noexcept
        {
            LazySrcLoc l;
            l.tag = Tag::NodeAbs;
            l.abs = n;
            return l;
        }
        static LazySrcLoc byte_offset(uint32_t o) noexcept
        {
            LazySrcLoc l;
            l.tag = Tag::ByteOffset;
            l.offset = o;
            return l;
        }
        static LazySrcLoc token_offset(uint32_t o) noexcept
        {
            LazySrcLoc l;
            l.tag = Tag::TokenOffset;
            l.offset = o;
            return l;
        }
        static LazySrcLoc node_relative(int32_t o) noexcept
        {
            LazySrcLoc l;
            l.tag = Tag::NodeOffset;
            l.node_offset = o;
            return l;
        }

        bool is_unneeded() const noexcept { return tag == Tag::Unneeded; }
    };

    // Resolve a LazySrcLoc to a concrete SrcLoc using the owning Decl.
    SrcLoc resolve_lazy_src(LazySrcLoc lazy, const Decl &decl) noexcept;

    // ===========================================================================
    // The central CIR container
    // ===========================================================================
    class CIR
    {
    public:
        // ---- SoA instruction storage -----------------------------------------
        // Each instruction is logically 9 bytes: 1 byte tag + 8 bytes data.
        std::vector<Inst::Tag> tags;
        std::vector<Inst::Data> data;

        // Variable-length payloads (indices into `extra` are stored in `data`).
        std::vector<uint32_t> extra;

        // Interned string pool. Index 0 is reserved as "no string".
        std::vector<uint8_t> string_bytes;

        // Hash buckets point into the intern pool without retaining unstable views.
        std::unordered_map<std::size_t, std::vector<uint32_t>> string_table;

        // Sparse LazySrcLoc side-table.
        std::unordered_map<uint32_t, LazySrcLoc> lazy_src_locs;

        // ---- construction ----------------------------------------------------
        CIR();
        CIR(const CIR &) = default;
        CIR &operator=(const CIR &) = default;
        CIR(CIR &&) noexcept = default;
        CIR &operator=(CIR &&) noexcept = default;
        ~CIR() = default;

        // ---- instruction emission -------------------------------------------
        InstRef push(Inst::Tag tag, Inst::Data d);
        InstRef push_with_src(Inst::Tag tag, Inst::Data d, LazySrcLoc src);

        // ---- accessors -------------------------------------------------------
        size_t size() const noexcept { return tags.size(); }
        bool empty() const noexcept { return tags.empty(); }
        Inst::Tag tag(InstRef ref) const;
        Inst::Data data_of(InstRef ref) const;

        bool valid_ref(InstRef ref) const noexcept;
        void clear();

        // ---- extra payload helpers ------------------------------------------
        uint32_t extra_append(uint32_t value);
        uint32_t extra_append(std::initializer_list<uint32_t> values);
        uint32_t extra_append(const uint32_t *values, size_t count);
        uint32_t extra_size() const noexcept { return static_cast<uint32_t>(extra.size()); }
        uint32_t extra_at(uint32_t idx) const;

        // ---- string interning -----------------------------------------------
        // Returns a 32-bit offset into `string_bytes`. Strings are null-terminated.
        uint32_t intern_string(std::string_view s);
        void rebuild_string_table();

        // Null-terminated access (Zig's default reference style).
        std::string_view null_terminated_string(uint32_t start) const;

        // Offset + length access (for strings that may contain embedded nulls).
        std::string_view string_with_len(uint32_t start, uint32_t len) const;

        uint32_t string_bytes_size() const noexcept
        {
            return static_cast<uint32_t>(string_bytes.size());
        }

        // ---- lazy source tracking -------------------------------------------
        void set_src(uint32_t inst_index, LazySrcLoc loc);
        std::optional<LazySrcLoc> get_src(uint32_t inst_index) const;
        SrcLoc resolve_src(uint32_t inst_index, const Decl &decl) const;

        // ---- debugging / sanity ---------------------------------------------
        // Asserts that the SoA arrays are the same length.
        bool invariants_hold() const noexcept;
    };

} // namespace cora::cir

#endif // CORA_CIR_CIR_H
