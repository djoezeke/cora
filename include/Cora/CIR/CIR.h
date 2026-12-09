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
            symbol_ref,
            len,
            cast,
            struct_type,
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

    // ---------------------------------------------------------------------------
    // Typed CIR values
    // ---------------------------------------------------------------------------
    enum class TypeKind : uint8_t
    {
        Invalid,
        Error,
        Void,
        Bool,
        Char,
        Int,
        UInt,
        Float,
        String,
        Null,
        Pointer,
        Array,
        Slice,
        Function,
        Struct,
        Enum,
        Unknown,
    };

    struct FieldInfo
    {
        std::string name;
        uint32_t type = 0;   // index into CIR::type_table
        uint32_t offset = 0; // field ordinal

        bool operator==(const FieldInfo &other) const noexcept
        {
            return name == other.name && type == other.type &&
                   offset == other.offset;
        }
    };

    struct TypeInfo
    {
        TypeKind kind = TypeKind::Invalid;
        uint16_t bit_width = 0;
        bool is_signed = false;
        uint32_t element = 0;   // pointer/array/slice element type
        uint64_t length = 0;    // array length
        uint32_t result = 0;    // function result type
        std::vector<uint32_t> params; // function parameter types
        std::vector<FieldInfo> fields; // struct fields
        std::string display;

        [[nodiscard]] bool operator==(const TypeInfo &other) const noexcept
        {
            return kind == other.kind && bit_width == other.bit_width &&
                   is_signed == other.is_signed && element == other.element &&
                   length == other.length && result == other.result &&
                   params == other.params && fields == other.fields &&
                   display == other.display;
        }
    };

    /// Per-instruction typing information. `is_place` distinguishes a typed
    /// location (alloca, deref, field/index projection) from a value.
    struct ValueInfo
    {
        uint32_t type = 0; // index into CIR::type_table; 0 means unknown
        bool is_place = false;
    };

    /// Structured control-flow metadata attached to `block` and `loop`
    /// instructions. It is stored out-of-line so the 9-byte instruction
    /// records remain unchanged.
    enum class TerminatorKind : uint8_t
    {
        None,
        Fallthrough,
        Branch,
        CondBranch,
        Return,
        Unreachable,
    };

    struct BlockInfo
    {
        TerminatorKind terminator = TerminatorKind::None;
        std::vector<uint32_t> arguments;  // block argument value refs
        std::vector<uint32_t> successors; // successor block refs
    };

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

        // Parallel typed-value metadata. Empty means the CIR predates typing.
        std::vector<ValueInfo> value_info;

        // Parallel block/terminator metadata. Empty means no CFG metadata.
        std::vector<BlockInfo> block_info;

        // Canonical type table. Index 0 is the invalid type.
        std::vector<TypeInfo> type_table;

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

        /// Replace an instruction in place. Used to resolve forward references
        /// when lowering structured control flow.
        void patch(InstRef ref, Inst::Tag tag, Inst::Data d);
        void patch_with_src(InstRef ref, Inst::Tag tag, Inst::Data d,
                            LazySrcLoc src);

        // ---- typing ----------------------------------------------------------
        uint32_t intern_type(const TypeInfo &info);
        uint32_t intern_type(std::string_view spelling);
        [[nodiscard]] const TypeInfo &type_info(uint32_t id) const;
        [[nodiscard]] std::string_view type_display(uint32_t id) const;
        void set_value_info(InstRef ref, ValueInfo info);
        [[nodiscard]] ValueInfo value_info_of(InstRef ref) const;
        void set_block_info(InstRef ref, BlockInfo info);
        [[nodiscard]] const BlockInfo *block_info_of(InstRef ref) const;

        // ---- accessors -------------------------------------------------------
        size_t size() const noexcept { return instructions.size(); }
        bool empty() const noexcept { return instructions.empty(); }
        Inst::Tag tag(InstRef ref) const;
        Inst::Data data_of(InstRef ref) const;

        bool valid_ref(InstRef ref) const noexcept;
        void clear();

        // ---- CFG validation --------------------------------------------------
        [[nodiscard]] bool validate_cfg(std::string *error = nullptr) const;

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
        bool has_type_info() const noexcept { return has_type_info_; }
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
        bool has_type_info_ = false;
    };

} // namespace cora::cir

#endif // CORA_CIR_CIR_H
