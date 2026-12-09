// ============================================================================
// Cora CIR — Compiler Intermediate Representation
// ============================================================================
// CIR storage uses:
//   1. Packed 9-byte instruction records (1B tag + 8B data).
//   2. String interning via a flat `string_bytes` pool + 32-bit offsets.
//   3. Packed per-instruction lazy source records and file metadata.
// ============================================================================
#ifndef CORA_CIR_CIR_H
#define CORA_CIR_CIR_H

#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace cora::cir
{

    // ---------------------------------------------------------------------------
    // Forward declarations
    // ---------------------------------------------------------------------------
    class CIR;

    // ---------------------------------------------------------------------------
    // Instruction reference — a stable index into the packed instruction array.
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

#pragma pack(push, 1)
    struct PackedInst
    {
        Inst::Tag tag = Inst::Tag::invalid;
        Inst::Data data = 0;
    };

    struct PackedLazySrcLoc
    {
        uint8_t tag = 0;
        uint32_t payload = 0;
    };
#pragma pack(pop)

    static_assert(sizeof(PackedInst) == 9);
    static_assert(sizeof(PackedLazySrcLoc) == 5);
    static_assert(sizeof(Inst::Tag) == 1);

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

    // Lazy source location; CIR stores it in a packed 5-byte record.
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
        // Packed records are also the on-disk instruction representation.
        std::vector<PackedInst> instructions;

        // Variable-length payloads (indices into `extra` are stored in `data`).
        std::vector<uint32_t> extra;

        // Interned string pool. Index 0 is reserved as "no string".
        std::vector<uint8_t> string_bytes;

        // One 5-byte lazy source record per instruction; Unneeded is the sentinel.
        std::vector<PackedLazySrcLoc> source_locations;

        // Source identity and path are shared by all instruction locations.
        uint32_t source_file_id = 0;
        uint32_t source_file_name_offset = 0;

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
        void reserve(size_t instruction_count, size_t extra_count,
                     size_t string_bytes_count);

        // ---- accessors -------------------------------------------------------
        size_t size() const noexcept { return instructions.size(); }
        bool empty() const noexcept { return instructions.empty(); }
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

        // Null-terminated access (Zig's default reference style).
        std::string_view null_terminated_string(uint32_t start) const;

        // Offset + length access (for strings that may contain embedded nulls).
        std::string_view string_with_len(uint32_t start, uint32_t len) const;

        uint32_t string_bytes_size() const noexcept
        {
            return static_cast<uint32_t>(string_bytes.size());
        }

        // ---- lazy source tracking -------------------------------------------
        void set_source_file(uint32_t file_id, std::string_view file_name);
        std::string_view source_file_name() const;
        void set_src(uint32_t inst_index, LazySrcLoc loc);
        std::optional<LazySrcLoc> get_src(uint32_t inst_index) const;
        SrcLoc resolve_src(uint32_t inst_index, const Decl &decl) const;

        // ---- debugging / sanity ---------------------------------------------
        // Checks packed instruction and source-location storage invariants.
        bool invariants_hold() const noexcept;
    };

    // Borrowed, allocation-free access to a complete CIR disk image. The image
    // must outlive the view; open() validates its layout without copying it.
    class CIRView
    {
    public:
        static std::optional<CIRView> open(std::span<const std::byte> bytes) noexcept;

        size_t size() const noexcept { return instruction_count_; }
        uint32_t source_file_id() const noexcept { return source_file_id_; }
        uint32_t source_file_name_offset() const noexcept
        {
            return source_file_name_offset_;
        }
        Inst::Tag tag(InstRef ref) const;
        Inst::Data data_of(InstRef ref) const;
        uint32_t extra_at(uint32_t index) const;
        std::string_view null_terminated_string(uint32_t offset) const;
        std::optional<LazySrcLoc> get_src(uint32_t instruction_index) const;

    private:
        std::span<const std::byte> bytes_;
        uint32_t instruction_count_ = 0;
        uint32_t extra_count_ = 0;
        uint32_t string_bytes_count_ = 0;
        uint32_t source_file_id_ = 0;
        uint32_t source_file_name_offset_ = 0;
        size_t instructions_offset_ = 0;
        size_t extra_offset_ = 0;
        size_t strings_offset_ = 0;
        size_t source_locations_offset_ = 0;
    };

} // namespace cora::cir

#endif // CORA_CIR_CIR_H
