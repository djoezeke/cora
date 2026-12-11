/**
 * @file CIR.h
 * @brief Defines Cora's compiler intermediate representation: packed
 *        instructions, interned string and type tables, lazy source
 *        locations, typed value metadata, and CFG block metadata.
 *
 * The representation mirrors Zig's ZIR: instructions are fixed nine-byte
 * records, while variable-length payloads, strings, and source locations live
 * in parallel indexed sections. All identifiers are 32-bit indices into a
 * table owned by the containing `CIR`; indices remain stable for the lifetime
 * of the container and across serialization.
 */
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
    class CIR; ///< Owning container for instructions, strings, and metadata.

    // ---------------------------------------------------------------------------
    // Instruction reference — a stable index into the packed instruction array.
    // ---------------------------------------------------------------------------
    /**
     * @brief Identifies one instruction by its position in `CIR::instructions`.
     *
     * References are 32-bit indices and are invalidated only when the owning
     * `CIR` is cleared or reordered. `UINT32_MAX` is the sentinel for an
     * invalid reference.
     */
    struct InstRef
    {
        uint32_t index = UINT32_MAX; ///< Instruction index, or `UINT32_MAX`.

        /**
         * @brief Returns true when this reference names an instruction.
         *
         * @return True when `index` is not the sentinel.
         */
        constexpr bool valid() const noexcept { return index != UINT32_MAX; }
        /**
         * @brief Converts the reference to its validity flag.
         *
         * @return True when the reference is valid.
         */
        constexpr explicit operator bool() const noexcept { return valid(); }
        /**
         * @brief Compares two instruction references.
         *
         * @param[in] o Reference to compare against.
         * @return True when both references name the same instruction.
         */
        constexpr bool operator==(const InstRef &o) const noexcept { return index == o.index; }
        /**
         * @brief Compares two instruction references for inequality.
         *
         * @param[in] o Reference to compare against.
         * @return True when the references name different instructions.
         */
        constexpr bool operator!=(const InstRef &o) const noexcept { return index != o.index; }

        /**
         * @brief Creates a reference for instruction `i`.
         *
         * @param[in] i Instruction index.
         * @return Reference wrapping `i`.
         */
        static constexpr InstRef make(uint32_t i) noexcept { return InstRef{i}; }
        /**
         * @brief Creates an invalid reference.
         *
         * @return Reference with the `UINT32_MAX` sentinel.
         */
        static constexpr InstRef invalid() noexcept { return InstRef{}; }
    };

    // ---------------------------------------------------------------------------
    // Instruction tag + payload (Zig ZIR: 1-byte tag + 8-byte data)
    // ---------------------------------------------------------------------------
    /**
     * @brief Instruction opcode and payload encoding.
     *
     * The eight-byte `Data` field is interpreted per opcode: literals store
     * values directly, binary operations store two 32-bit `InstRef` indices,
     * and variable-length forms store an offset/count pair into `CIR::extra`.
     */
    struct Inst
    {
        /**
         * @brief Opcode discriminator stored in the first byte of a record.
         */
        enum class Tag : uint8_t
        {
            int_literal,    ///< Integer literal; `Data` is the bit pattern.
            float_literal,  ///< Floating literal; `Data` is the bit pattern.
            string_literal, ///< String; `Data` is a string-table offset.
            bool_literal,   ///< Boolean literal; `Data` is 0 or 1.
            char_literal,   ///< Character literal; `Data` is the scalar value.
            null_literal,   ///< Null literal; `Data` is unused.

            add,     ///< Addition of two operands.
            sub,     ///< Subtraction of two operands.
            mul,     ///< Multiplication of two operands.
            div,     ///< Division of two operands.
            mod,     ///< Remainder of two operands.
            bit_and, ///< Bitwise AND of two operands.
            bit_or,  ///< Bitwise OR of two operands.
            bit_xor, ///< Bitwise XOR of two operands.
            shl,     ///< Left shift of two operands.
            shr,     ///< Right shift of two operands.
            eq,      ///< Equality comparison.
            neq,     ///< Inequality comparison.
            lt,      ///< Less-than comparison.
            lte,     ///< Less-than-or-equal comparison.
            gt,      ///< Greater-than comparison.
            gte,     ///< Greater-than-or-equal comparison.
            and_,    ///< Short-circuit logical AND.
            or_,     ///< Short-circuit logical OR.
            neg,     ///< Arithmetic negation of one operand.
            not_,    ///< Logical negation of one operand.
            bit_not, ///< Bitwise complement of one operand.

            function,       ///< Function definition with a body block and parameters.
            symbol,         ///< Unresolved symbol name; `Data` is a string offset.
            param,          ///< Function parameter binding.
            alloca,         ///< Stack slot binding.
            store,          ///< Store a value into a place.
            load,           ///< Load a value from a place.
            aggregate_init, ///< Aggregate literal built from element references.
            field_access,   ///< Struct field projection; `Data` holds base and ordinal.
            index,          ///< Array/slice indexing; `Data` holds base and index refs.
            addr_of,        ///< Address-of a place.
            deref,          ///< Dereference a pointer place.
            call,           ///< Call a callee with references into `extra`.
            ret,            ///< Return from the current function.
            block,          ///< Ordered instruction block.
            loop,           ///< Loop block with a continue target.
            br,             ///< Unconditional branch; `Data` is the target ref.
            condbr,         ///< Conditional branch into `extra`.
            symbol_ref,     ///< Resolved symbol with canonical `SymbolId`.
            len,            ///< Length of an array or slice.
            cast,           ///< Type conversion into `extra`.
            struct_type,    ///< Struct type declaration.
            invalid,        ///< Placeholder or invalid opcode.
        };

        using Data = uint64_t; ///< Eight-byte payload matching ZIR's `Data`.

        /**
         * @brief Returns the canonical spelling of `tag` for diagnostics.
         *
         * @param[in] tag Opcode to name.
         * @return Null-terminated, static opcode name.
         */
        static const char *tag_name(Tag tag) noexcept;
    };

#pragma pack(push, 1)
    /**
     * @brief On-disk and in-memory instruction record.
     *
     * The packed layout is exactly nine bytes: one tag byte followed by an
     * eight-byte little-endian payload.
     */
    struct PackedInst
    {
        Inst::Tag tag = Inst::Tag::invalid; ///< Opcode discriminator.
        Inst::Data data = 0;                ///< Opcode-specific payload.
    };

    /**
     * @brief Packed five-byte lazy source-location record.
     *
     * The tag selects how `payload` is interpreted by `LazySrcLoc`.
     */
    struct PackedLazySrcLoc
    {
        uint8_t tag = 0;      ///< `LazySrcLoc::Tag` as a byte.
        uint32_t payload = 0; ///< Tag-specific absolute or relative offset.
    };
#pragma pack(pop)

    static_assert(sizeof(PackedInst) == 9);
    static_assert(sizeof(PackedLazySrcLoc) == 5);
    static_assert(sizeof(Inst::Tag) == 1);

    // ---------------------------------------------------------------------------
    // Source-location tracking (mirrors Zig's LazySrcLoc / SrcLoc)
    // ---------------------------------------------------------------------------

    /**
     * @brief Fully resolved source position.
     *
     * A location is valid when `file_id` is non-zero. Byte offsets are
     * zero-based offsets into the source text identified by `file_id`.
     */
    struct SrcLoc
    {
        uint32_t file_id = 0;     ///< Stable source-file identifier; 0 is invalid.
        uint32_t byte_offset = 0; ///< Zero-based byte offset in the file.

        /**
         * @brief Returns true when the location identifies a source file.
         *
         * @return True when `file_id` is non-zero.
         */
        bool is_valid() const noexcept { return file_id != 0; }
    };

    /**
     * @brief Owning declaration context for resolving relative locations.
     *
     * Relative `LazySrcLoc` tags are interpreted against the declaration's
     * base byte and AST-node offsets.
     */
    struct Decl
    {
        uint32_t file_id = 0;     ///< Stable source-file identifier.
        uint32_t byte_offset = 0; ///< Byte offset of the declaration start.
        uint32_t node_offset = 0; ///< AST node offset of the declaration start.
    };

    /**
     * @brief Compact source location that is resolved on demand.
     *
     * Absolute tags carry a fully resolved byte/token/node offset. Relative
     * tags carry an offset from the current `Decl`; `NodeOffsetBinLhs` and
     * `NodeOffsetBinRhs` additionally select the left or right operand of a
     * binary expression. The structure is stored on disk as five bytes.
     */
    struct LazySrcLoc
    {
        /**
         * @brief Selects how the payload field is interpreted.
         */
        enum class Tag : uint8_t
        {
            Unneeded,         ///< No source location is associated.
            EntireFile,       ///< The whole source file.
            ByteAbs,          ///< Absolute byte offset.
            TokenAbs,         ///< Absolute token index.
            NodeAbs,          ///< Absolute AST node index.
            ByteOffset,       ///< Byte offset relative to the declaration.
            TokenOffset,      ///< Token offset relative to the declaration.
            NodeOffset,       ///< AST node offset relative to the declaration.
            NodeOffsetBinLhs, ///< Left operand of a declaration-relative binary node.
            NodeOffsetBinRhs, ///< Right operand of a declaration-relative binary node.
        };

        Tag tag = Tag::Unneeded; ///< Interpretation of `abs`/`offset`.

        /**
         * @brief Tag-specific payload.
         *
         * Only the member matching `tag` is active; the others share storage.
         */
        union
        {
            uint32_t abs = 0;    ///< Payload for `ByteAbs`, `TokenAbs`, `NodeAbs`.
            uint32_t offset;     ///< Payload for `ByteOffset`, `TokenOffset`.
            int32_t node_offset; ///< Payload for the node-relative tags.
        };

        /**
         * @brief Creates an `Unneeded` location.
         *
         * @return Location with no associated source position.
         */
        static LazySrcLoc unneeded() noexcept { return LazySrcLoc{Tag::Unneeded, {0}}; }
        /**
         * @brief Creates an `EntireFile` location.
         *
         * @return Location that resolves to the start of the whole file.
         */
        static LazySrcLoc entire_file() noexcept { return LazySrcLoc{Tag::EntireFile, {0}}; }
        /**
         * @brief Creates an absolute byte location.
         *
         * @param[in] b Zero-based byte offset.
         * @return Absolute byte location.
         */
        static LazySrcLoc byte_abs(uint32_t b) noexcept
        {
            LazySrcLoc l;
            l.tag = Tag::ByteAbs;
            l.abs = b;
            return l;
        }
        /**
         * @brief Creates an absolute token location.
         *
         * @param[in] t Token index.
         * @return Absolute token location.
         */
        static LazySrcLoc token_abs(uint32_t t) noexcept
        {
            LazySrcLoc l;
            l.tag = Tag::TokenAbs;
            l.abs = t;
            return l;
        }
        /**
         * @brief Creates an absolute AST-node location.
         *
         * @param[in] n AST node index.
         * @return Absolute node location.
         */
        static LazySrcLoc node_abs(uint32_t n) noexcept
        {
            LazySrcLoc l;
            l.tag = Tag::NodeAbs;
            l.abs = n;
            return l;
        }
        /**
         * @brief Creates a declaration-relative byte location.
         *
         * @param[in] o Byte offset from the declaration start.
         * @return Relative byte location.
         */
        static LazySrcLoc byte_offset(uint32_t o) noexcept
        {
            LazySrcLoc l;
            l.tag = Tag::ByteOffset;
            l.offset = o;
            return l;
        }
        /**
         * @brief Creates a declaration-relative token location.
         *
         * @param[in] o Token offset from the declaration start.
         * @return Relative token location.
         */
        static LazySrcLoc token_offset(uint32_t o) noexcept
        {
            LazySrcLoc l;
            l.tag = Tag::TokenOffset;
            l.offset = o;
            return l;
        }
        /**
         * @brief Creates a declaration-relative AST-node location.
         *
         * @param[in] o Signed node offset from the declaration base.
         * @return Relative node location.
         */
        static LazySrcLoc node_relative(int32_t o) noexcept
        {
            LazySrcLoc l;
            l.tag = Tag::NodeOffset;
            l.node_offset = o;
            return l;
        }

        /**
         * @brief Returns true when no source position is associated.
         *
         * @return True when `tag` is `Unneeded`.
         */
        bool is_unneeded() const noexcept { return tag == Tag::Unneeded; }
    };

    /**
     * @brief Resolves `lazy` to a concrete source location.
     *
     * Absolute tags ignore `decl`; relative tags add their payload to the
     * declaration's byte or node base. The binary-operand tags resolve to the
     * left or right operand node of the declaration's binary expression.
     *
     * @param[in] lazy Location to resolve.
     * @param[in] decl Owning declaration context.
     * @return Concrete location; `file_id` is zero when it cannot be resolved.
     */
    SrcLoc resolve_lazy_src(LazySrcLoc lazy, const Decl &decl) noexcept;

    // ---------------------------------------------------------------------------
    // Typed CIR values
    // ---------------------------------------------------------------------------
    /**
     * @brief High-level classification of a canonical CIR type.
     */
    enum class TypeKind : uint8_t
    {
        Invalid,  ///< No type; index zero of the type table.
        Error,    ///< Type produced after a prior error.
        Void,     ///< No value.
        Bool,     ///< Boolean value.
        Char,     ///< Unicode scalar character.
        Int,      ///< Signed integer.
        UInt,     ///< Unsigned integer.
        Float,    ///< Floating-point value.
        String,   ///< String literal or string value.
        Null,     ///< Null literal type.
        Pointer,  ///< Pointer to another type.
        Array,    ///< Fixed-length array.
        Slice,    ///< Pointer/length slice.
        Function, ///< Function signature.
        Struct,   ///< Struct with named fields.
        Enum,     ///< Enumeration type.
        Unknown,  ///< Not yet inferred; compatible with any type.
    };

    /**
     * @brief One named field of a struct type.
     */
    struct FieldInfo
    {
        std::string name;    ///< Field spelling.
        uint32_t type = 0;   ///< Index into `CIR::type_table`.
        uint32_t offset = 0; ///< Field ordinal (and layout offset).

        /**
         * @brief Compares two field descriptions structurally.
         *
         * @param[in] other Field to compare against.
         * @return True when name, type, and offset are equal.
         */
        bool operator==(const FieldInfo &other) const noexcept
        {
            return name == other.name && type == other.type &&
                   offset == other.offset;
        }
    };

    /**
     * @brief Canonical description of one CIR type.
     *
     * Types are interned by structural equality, so two structurally identical
     * descriptions share one index in `CIR::type_table`.
     */
    struct TypeInfo
    {
        TypeKind kind = TypeKind::Invalid; ///< Type classification.
        uint16_t bit_width = 0;            ///< Integer/float width in bits.
        bool is_signed = false;            ///< True for signed numeric types.
        uint32_t element = 0;              ///< Pointer/array/slice element type index.
        uint64_t length = 0;               ///< Array length in elements.
        uint32_t result = 0;               ///< Function result type index.
        std::vector<uint32_t> params;      ///< Function parameter type indices.
        std::vector<FieldInfo> fields;     ///< Struct fields in declaration order.
        std::string display;               ///< Human-readable type spelling.

        /**
         * @brief Compares two type descriptions structurally.
         *
         * @param[in] other Type to compare against.
         * @return True when every field, parameter, and display string match.
         */
        [[nodiscard]] bool operator==(const TypeInfo &other) const noexcept
        {
            return kind == other.kind && bit_width == other.bit_width &&
                   is_signed == other.is_signed && element == other.element &&
                   length == other.length && result == other.result &&
                   params == other.params && fields == other.fields &&
                   display == other.display;
        }
    };

    /**
     * @brief Per-instruction typing information.
     *
     * `is_place` distinguishes a typed location (alloca, deref, field/index
     * projection) from a value. An empty `CIR::value_info` means the CIR
     * predates typed metadata and the verifier skips type checks.
     */
    struct ValueInfo
    {
        uint32_t type = 0;     ///< Index into `CIR::type_table`; 0 means unknown.
        bool is_place = false; ///< True when the instruction denotes a place.
    };

    /**
     * @brief Structured control-flow metadata for a block or loop.
     *
     * Stored out-of-line so the nine-byte instruction records remain
     * unchanged.
     */
    enum class TerminatorKind : uint8_t
    {
        None,        ///< No explicit terminator.
        Fallthrough, ///< Control falls through to the next instruction.
        Branch,      ///< Unconditional branch.
        CondBranch,  ///< Two-way conditional branch.
        Return,      ///< Function return.
        Unreachable, ///< Control cannot continue past this point.
    };

    /**
     * @brief CFG metadata attached to a `block` or `loop` instruction.
     */
    struct BlockInfo
    {
        TerminatorKind terminator = TerminatorKind::None; ///< Exit kind.
        std::vector<uint32_t> arguments;                  ///< Block argument value references.
        std::vector<uint32_t> successors;                 ///< Successor block references.
    };

    // ===========================================================================
    // The central CIR container
    // ===========================================================================
    /**
     * @brief Owns one function or translation unit's intermediate representation.
     *
     * The container is a value type: copies are deep, moves transfer storage,
     * and all internal references remain valid until the corresponding vector
     * is reallocated. `extra`, `string_bytes`, `source_locations`,
     * `value_info`, `block_info`, and `type_table` are parallel tables indexed
     * by the payloads stored in `instructions`.
     *
     * The class performs no locking. Concurrent readers are safe once the CIR
     * is fully built; mutation requires external synchronization.
     */
    class CIR
    {
    public:
        // Packed records are also the on-disk instruction representation.
        std::vector<PackedInst> instructions; ///< Linear instruction stream.

        // Variable-length payloads (indices into `extra` are stored in `data`).
        std::vector<uint32_t> extra; ///< Shared variable-length payload words.

        // Interned string pool. Index 0 is reserved as "no string".
        std::vector<uint8_t> string_bytes; ///< Null-terminated string pool.

        // One 5-byte lazy source record per instruction; Unneeded is the sentinel.
        std::vector<PackedLazySrcLoc> source_locations; ///< Per-instruction locations.

        // Parallel typed-value metadata. Empty means the CIR predates typing.
        std::vector<ValueInfo> value_info; ///< Per-instruction type/place metadata.

        // Parallel block/terminator metadata. Empty means no CFG metadata.
        std::vector<BlockInfo> block_info; ///< Per-block CFG metadata.

        // Canonical type table. Index 0 is the invalid type.
        std::vector<TypeInfo> type_table; ///< Interned canonical type descriptions.

        // Source identity and path are shared by all instruction locations.
        uint32_t source_file_id = 0;          ///< Stable source-file identifier.
        uint32_t source_file_name_offset = 0; ///< Offset of the source path string.

        // ---- construction ----------------------------------------------------
        CIR();                                     ///< Creates an empty CIR with the invalid type at index zero.
        CIR(const CIR &) = default;                ///< Copies every section.
        CIR &operator=(const CIR &) = default;     ///< Deep-copies every section.
        CIR(CIR &&) noexcept = default;            ///< Transfers storage without copying.
        CIR &operator=(CIR &&) noexcept = default; ///< Transfers storage without copying.
        ~CIR() = default;                          ///< Releases all owned sections.

        // ---- instruction emission -------------------------------------------
        /**
         * @brief Appends an instruction with an `Unneeded` source location.
         *
         * @param[in] tag Opcode to emit.
         * @param[in] d Opcode-specific payload.
         * @return Reference to the newly appended instruction.
         */
        InstRef push(Inst::Tag tag, Inst::Data d);
        /**
         * @brief Appends an instruction with an explicit lazy source location.
         *
         * @param[in] tag Opcode to emit.
         * @param[in] d Opcode-specific payload.
         * @param[in] src Source location to attach.
         * @return Reference to the newly appended instruction.
         */
        InstRef push_with_src(Inst::Tag tag, Inst::Data d, LazySrcLoc src);
        /**
         * @brief Reserves capacity for the three primary storage sections.
         *
         * Reserving before emission keeps instruction, extra, and string
         * references stable while lowering builds the function.
         *
         * @param[in] instruction_count Instruction records to reserve.
         * @param[in] extra_count Extra payload words to reserve.
         * @param[in] string_bytes_count String-pool bytes to reserve.
         */
        void reserve(size_t instruction_count, size_t extra_count,
                     size_t string_bytes_count);

        /**
         * @brief Replaces an instruction in place.
         *
         * Used to resolve forward references when lowering structured control
         * flow. `ref` must be valid.
         *
         * @param[in] ref Instruction to replace.
         * @param[in] tag New opcode.
         * @param[in] d New payload.
         */
        void patch(InstRef ref, Inst::Tag tag, Inst::Data d);
        /**
         * @brief Replaces an instruction and its source location in place.
         *
         * @param[in] ref Instruction to replace.
         * @param[in] tag New opcode.
         * @param[in] d New payload.
         * @param[in] src New source location.
         */
        void patch_with_src(InstRef ref, Inst::Tag tag, Inst::Data d,
                            LazySrcLoc src);

        // ---- typing ----------------------------------------------------------
        /**
         * @brief Interns a structural type description.
         *
         * @param[in] info Type to intern.
         * @return Stable index into `type_table`; never zero.
         */
        uint32_t intern_type(const TypeInfo &info);
        /**
         * @brief Interns a type from its source spelling.
         *
         * Recognizes built-in spellings such as `i32`, `u8`, `f32`, `bool`,
         * `char`, `void`, and pointer/array forms; unrecognized spellings
         * produce an `Unknown` type with the spelling preserved.
         *
         * @param[in] spelling Type spelling.
         * @return Stable index into `type_table`; never zero.
         */
        uint32_t intern_type(std::string_view spelling);
        /**
         * @brief Returns the description for an interned type.
         *
         * @param[in] id Type index; out-of-range indices yield the invalid type.
         * @return Reference to the canonical type description.
         */
        [[nodiscard]] const TypeInfo &type_info(uint32_t id) const;
        /**
         * @brief Returns the display spelling for an interned type.
         *
         * @param[in] id Type index.
         * @return Canonical spelling, or an empty view for an invalid index.
         */
        [[nodiscard]] std::string_view type_display(uint32_t id) const;
        /**
         * @brief Attaches typed-value metadata to an instruction.
         *
         * @param[in] ref Instruction to annotate.
         * @param[in] info Type and place flag.
         */
        void set_value_info(InstRef ref, ValueInfo info);
        /**
         * @brief Returns typed-value metadata for an instruction.
         *
         * @param[in] ref Instruction to inspect.
         * @return Stored metadata, or a default `ValueInfo` when absent.
         */
        [[nodiscard]] ValueInfo value_info_of(InstRef ref) const;
        /**
         * @brief Attaches CFG metadata to a block instruction.
         *
         * @param[in] ref Block instruction to annotate.
         * @param[in] info Terminator, arguments, and successors.
         */
        void set_block_info(InstRef ref, BlockInfo info);
        /**
         * @brief Returns CFG metadata for a block instruction.
         *
         * @param[in] ref Block instruction to inspect.
         * @return Metadata pointer, or `nullptr` when none is attached.
         */
        [[nodiscard]] const BlockInfo *block_info_of(InstRef ref) const;

        // ---- accessors -------------------------------------------------------
        /// @brief Returns the number of instructions.
        size_t size() const noexcept { return instructions.size(); }
        /// @brief Returns true when no instructions have been emitted.
        bool empty() const noexcept { return instructions.empty(); }
        /**
         * @brief Returns the opcode at `ref`.
         *
         * @param[in] ref Instruction reference.
         * @return Opcode, or `Inst::Tag::invalid` for an invalid reference.
         */
        Inst::Tag tag(InstRef ref) const;
        /**
         * @brief Returns the payload at `ref`.
         *
         * @param[in] ref Instruction reference.
         * @return Raw payload, or zero for an invalid reference.
         */
        Inst::Data data_of(InstRef ref) const;

        /**
         * @brief Returns true when `ref` names an existing instruction.
         *
         * @param[in] ref Reference to test.
         * @return True when the index is in range.
         */
        bool valid_ref(InstRef ref) const noexcept;
        /// @brief Removes every instruction, payload, string, and metadata entry.
        void clear();

        // ---- CFG validation --------------------------------------------------
        /**
         * @brief Validates block/terminator structure and reachability.
         *
         * Checks that every successor names a block, that terminators and
         * successor counts agree, and that every block is reachable from the
         * first block. Emits the first failure into `error`.
         *
         * @param[out] error Optional diagnostic message.
         * @return True when the CFG is well formed.
         */
        [[nodiscard]] bool validate_cfg(std::string *error = nullptr) const;

        // ---- extra payload helpers ------------------------------------------
        /**
         * @brief Appends one word to `extra`.
         *
         * @param[in] value Word to append.
         * @return Index of the appended word.
         */
        uint32_t extra_append(uint32_t value);
        /**
         * @brief Appends several words to `extra`.
         *
         * @param[in] values Words to append.
         * @return Index of the first appended word.
         */
        uint32_t extra_append(std::initializer_list<uint32_t> values);
        /**
         * @brief Appends a range of words to `extra`.
         *
         * @param[in] values Pointer to the first word; may be null when
         *        `count` is zero.
         * @param[in] count Number of words to append.
         * @return Index of the first appended word.
         */
        uint32_t extra_append(const uint32_t *values, size_t count);
        /// @brief Returns the number of words currently in `extra`.
        uint32_t extra_size() const noexcept { return static_cast<uint32_t>(extra.size()); }
        /**
         * @brief Returns one extra word.
         *
         * @param[in] idx Word index.
         * @return Word value, or zero when out of range.
         */
        uint32_t extra_at(uint32_t idx) const;

        // ---- string interning -----------------------------------------------
        // Returns a 32-bit offset into `string_bytes`. Strings are null-terminated.
        /**
         * @brief Interns a null-terminated string in the string pool.
         *
         * Repeated spellings return the same offset. The empty string is
         * interned once and never occupies offset zero.
         *
         * @param[in] s String to intern; embedded nulls are preserved but the
         *        returned view is null-terminated at the first embedded null.
         * @return Offset into `string_bytes`.
         */
        uint32_t intern_string(std::string_view s);

        // Null-terminated access (Zig's default reference style).
        /**
         * @brief Returns a null-terminated view starting at `start`.
         *
         * @param[in] start Offset into `string_bytes`.
         * @return View ending at the next null byte, or empty when invalid.
         */
        std::string_view null_terminated_string(uint32_t start) const;

        // Offset + length access (for strings that may contain embedded nulls).
        /**
         * @brief Returns a length-bounded view into the string pool.
         *
         * @param[in] start Offset into `string_bytes`.
         * @param[in] len Number of bytes to expose.
         * @return View clamped to the pool bounds.
         */
        std::string_view string_with_len(uint32_t start, uint32_t len) const;

        /// @brief Returns the number of bytes in the string pool.
        uint32_t string_bytes_size() const noexcept
        {
            return static_cast<uint32_t>(string_bytes.size());
        }

        // ---- lazy source tracking -------------------------------------------
        /**
         * @brief Sets the shared source-file identity and path.
         *
         * @param[in] file_id Stable source-file identifier.
         * @param[in] file_name Source path interned into the string pool.
         */
        void set_source_file(uint32_t file_id, std::string_view file_name);
        /**
         * @brief Returns the source-file path stored in the string pool.
         *
         * @return Path view, or empty when no path was set.
         */
        std::string_view source_file_name() const;
        /**
         * @brief Stores a lazy source location for one instruction.
         *
         * @param[in] inst_index Instruction index.
         * @param[in] loc Location to store; out-of-range indices are ignored.
         */
        void set_src(uint32_t inst_index, LazySrcLoc loc);
        /**
         * @brief Returns the lazy source location for one instruction.
         *
         * @param[in] inst_index Instruction index.
         * @return Location, or `std::nullopt` when absent or unneeded.
         */
        std::optional<LazySrcLoc> get_src(uint32_t inst_index) const;
        /**
         * @brief Resolves an instruction's lazy location against `decl`.
         *
         * @param[in] inst_index Instruction index.
         * @param[in] decl Owning declaration context.
         * @return Concrete location; `file_id` is the CIR source file for
         *         absolute locations and zero when no location is stored.
         */
        SrcLoc resolve_src(uint32_t inst_index, const Decl &decl) const;

        // ---- debugging / sanity ---------------------------------------------
        // Checks packed instruction and source-location storage invariants.
        /**
         * @brief Checks storage invariants without validating the program.
         *
         * Verifies that the instruction and source-location arrays have equal
         * lengths, the string pool is non-empty, the type table starts with
         * the invalid type, and every metadata table is either empty or sized
         * to the instruction count.
         *
         * @return True when the storage invariants hold.
         */
        bool invariants_hold() const noexcept;
    };

    /**
     * @brief Borrowed, allocation-free view over a serialized CIR image.
     *
     * The view validates the disk header and section bounds in `open()` and
     * then exposes instruction records directly from the caller's memory. The
     * backing image must outlive the view; no data is copied or owned.
     */
    class CIRView
    {
    public:
        /**
         * @brief Validates a serialized CIR image and creates a borrowed view.
         *
         * Rejects truncated images, unsupported versions, inconsistent
         * section sizes, and out-of-range string references without
         * allocating.
         *
         * @param[in] bytes Complete serialized image.
         * @return View when the image is valid, otherwise `std::nullopt`.
         */
        static std::optional<CIRView> open(std::span<const std::byte> bytes) noexcept;

        /// @brief Returns the number of instructions in the image.
        size_t size() const noexcept { return instruction_count_; }
        /// @brief Returns the stable source-file identifier stored in the header.
        uint32_t source_file_id() const noexcept { return source_file_id_; }
        /// @brief Returns the string-pool offset of the source path.
        uint32_t source_file_name_offset() const noexcept
        {
            return source_file_name_offset_;
        }
        /// @brief Returns true when the image carries typed value metadata.
        bool has_type_info() const noexcept { return has_type_info_; }
        /**
         * @brief Returns the opcode at `ref`.
         *
         * @param[in] ref Instruction reference.
         * @return Opcode, or `Inst::Tag::invalid` when out of range.
         */
        Inst::Tag tag(InstRef ref) const;
        /**
         * @brief Returns the payload at `ref`.
         *
         * @param[in] ref Instruction reference.
         * @return Raw payload, or zero when out of range.
         */
        Inst::Data data_of(InstRef ref) const;
        /**
         * @brief Returns one word from the serialized extra section.
         *
         * @param[in] index Word index.
         * @return Word value, or zero when out of range.
         */
        uint32_t extra_at(uint32_t index) const;
        /**
         * @brief Returns a null-terminated string from the serialized pool.
         *
         * @param[in] offset Offset into the string section.
         * @return View ending at the next null byte, or empty when invalid.
         */
        std::string_view null_terminated_string(uint32_t offset) const;
        /**
         * @brief Returns the lazy source location for an instruction.
         *
         * @param[in] instruction_index Instruction index.
         * @return Location, or `std::nullopt` when absent or unneeded.
         */
        std::optional<LazySrcLoc> get_src(uint32_t instruction_index) const;

    private:
        std::span<const std::byte> bytes_;     ///< Borrowed serialized image.
        uint32_t instruction_count_ = 0;       ///< Number of instruction records.
        uint32_t extra_count_ = 0;             ///< Number of extra payload words.
        uint32_t string_bytes_count_ = 0;      ///< Number of string-pool bytes.
        uint32_t source_file_id_ = 0;          ///< Source-file identifier from header.
        uint32_t source_file_name_offset_ = 0; ///< Source path string offset.
        size_t instructions_offset_ = 0;       ///< Byte offset of instruction records.
        size_t extra_offset_ = 0;              ///< Byte offset of extra words.
        size_t strings_offset_ = 0;            ///< Byte offset of string bytes.
        size_t source_locations_offset_ = 0;   ///< Byte offset of location records.
        bool has_type_info_ = false;           ///< True when typed metadata follows.
    };

} // namespace cora::cir

#endif // CORA_CIR_CIR_H
