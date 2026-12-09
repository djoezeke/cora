#ifndef CORA_SUPPORT_INTERNPOOL_H
#define CORA_SUPPORT_INTERNPOOL_H

#include <Cora/Support/SourceLocation.h>

#include <cstddef>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace cora::support
{

    using StringId = std::uint32_t;
    inline constexpr StringId INVALID_STRING_ID = 0;

    using SymbolId = std::uint32_t;
    inline constexpr SymbolId INVALID_SYMBOL_ID = 0;

    using TypeId = std::uint32_t;
    inline constexpr TypeId INVALID_TYPE_ID = 0;

    using ValueId = std::uint32_t;
    inline constexpr ValueId INVALID_VALUE_ID = 0;

    // -----------------------------------------------------------------------
    // Canonical types
    // -----------------------------------------------------------------------
    enum class TypeTag : std::uint8_t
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
        Generic,
        Unknown,
    };

    struct TypeKey
    {
        TypeTag tag = TypeTag::Invalid;
        TypeId element = INVALID_TYPE_ID;
        TypeId return_type = INVALID_TYPE_ID;
        std::uint64_t length = 0;
        std::uint16_t bit_width = 0;
        bool is_signed = false;
        StringId name = INVALID_STRING_ID;
        std::vector<TypeId> params;

        [[nodiscard]] bool operator==(const TypeKey &other) const noexcept
        {
            return tag == other.tag && element == other.element &&
                   return_type == other.return_type && length == other.length &&
                   bit_width == other.bit_width && is_signed == other.is_signed &&
                   name == other.name && params == other.params;
        }
    };

    struct TypeKeyHash
    {
        [[nodiscard]] std::size_t operator()(const TypeKey &key) const noexcept;
    };

    struct StructField
    {
        StringId name = INVALID_STRING_ID;
        TypeId type = INVALID_TYPE_ID;
        std::uint32_t offset = 0;
    };

    struct InternedType
    {
        TypeKey key;
        std::string display;
        std::vector<StructField> fields;
    };

    // -----------------------------------------------------------------------
    // Canonical comptime values
    // -----------------------------------------------------------------------
    enum class ValueTag : std::uint8_t
    {
        Invalid,
        Int,
        UInt,
        Float,
        String,
        Bool,
        Char,
        Null,
        Aggregate,
    };

    struct ValueKey
    {
        ValueTag tag = ValueTag::Invalid;
        TypeId type = INVALID_TYPE_ID;
        std::uint64_t bits = 0;
        StringId string = INVALID_STRING_ID;
        std::vector<ValueId> elements;

        [[nodiscard]] bool operator==(const ValueKey &other) const noexcept
        {
            return tag == other.tag && type == other.type && bits == other.bits &&
                   string == other.string && elements == other.elements;
        }
    };

    struct ValueKeyHash
    {
        [[nodiscard]] std::size_t operator()(const ValueKey &key) const noexcept;
    };

    struct InternedValue
    {
        ValueKey key;
    };

    // -----------------------------------------------------------------------
    // Dependency graph (file/module level)
    // -----------------------------------------------------------------------
    enum class DependencyKind : std::uint8_t
    {
        Import,
        Type,
        Value,
        Decl,
        Member,
    };

    struct DependencyEdge
    {
        core::FileID from = core::INVALID_FILE_ID;
        core::FileID to = core::INVALID_FILE_ID;
        DependencyKind kind = DependencyKind::Import;
        StringId label = INVALID_STRING_ID;

        [[nodiscard]] bool operator==(const DependencyEdge &other) const noexcept
        {
            return from == other.from && to == other.to && kind == other.kind &&
                   label == other.label;
        }
    };

    struct InternStats
    {
        std::size_t strings = 0;
        std::size_t string_bytes = 0;
        std::size_t string_hits = 0;
        std::size_t symbols = 0;
        std::size_t types = 0;
        std::size_t type_hits = 0;
        std::size_t values = 0;
        std::size_t value_hits = 0;
        std::size_t dependency_edges = 0;
    };

    // -----------------------------------------------------------------------
    // InternPool
    //
    // Canonical storage shared by all files in a compilation unit. String,
    // symbol, type, and comptime-value interning are deduplicated and stable
    // for the lifetime of the pool. The pool is thread-safe so parallel
    // lowering jobs can share one instance.
    // -----------------------------------------------------------------------
    class InternPool
    {
    public:
        InternPool();
        InternPool(const InternPool &) = delete;
        InternPool &operator=(const InternPool &) = delete;
        InternPool(InternPool &&) = delete;
        InternPool &operator=(InternPool &&) = delete;
        ~InternPool() = default;

        // ---- strings / symbols -------------------------------------------
        StringId intern_string(std::string_view text);
        [[nodiscard]] std::string_view string(StringId id) const;
        [[nodiscard]] std::string_view string_or_empty(StringId id) const;

        SymbolId intern_symbol(std::string_view text);
        [[nodiscard]] std::string_view symbol_name(SymbolId id) const;

        // ---- types --------------------------------------------------------
        TypeId intern_type(const TypeKey &key);
        [[nodiscard]] const InternedType &type(TypeId id) const;
        [[nodiscard]] bool is_valid(TypeId id) const noexcept
        {
            return id != INVALID_TYPE_ID;
        }

        TypeId error_type();
        TypeId void_type();
        TypeId bool_type();
        TypeId char_type();
        TypeId int_type(unsigned bit_width, bool is_signed = true);
        TypeId float_type(unsigned bit_width = 64);
        TypeId string_type();
        TypeId null_type();
        TypeId unknown_type();
        TypeId pointer(TypeId pointee);
        TypeId array(TypeId element, std::uint64_t length);
        TypeId slice(TypeId element);
        TypeId function(std::vector<TypeId> params, TypeId result);
        TypeId struct_type(std::string_view name);
        TypeId enum_type(std::string_view name);
        TypeId define_struct(std::string_view name,
                             std::vector<StructField> fields);
        [[nodiscard]] const std::vector<StructField> &fields(TypeId id) const;
        [[nodiscard]] const StructField *find_field(TypeId id,
                                                    std::string_view name) const;
        [[nodiscard]] TypeId pointee(TypeId id) const;
        [[nodiscard]] TypeId element(TypeId id) const;

        /// Parse a source type spelling such as `i32`, `*Point`, `[u8; 16]`,
        /// or `fn(i32, i32) -> i32`. Unknown names become nominal struct types.
        TypeId parse_type(std::string_view text);

        [[nodiscard]] std::string describe(TypeId id) const;

        // ---- comptime values ---------------------------------------------
        ValueId intern_value(const ValueKey &key);
        ValueId intern_int(std::int64_t value, TypeId type = INVALID_TYPE_ID);
        ValueId intern_uint(std::uint64_t value, TypeId type = INVALID_TYPE_ID);
        ValueId intern_float(double value, TypeId type = INVALID_TYPE_ID);
        ValueId intern_bool(bool value);
        ValueId intern_char(char32_t value, TypeId type = INVALID_TYPE_ID);
        ValueId intern_string_value(std::string_view value,
                                    TypeId type = INVALID_TYPE_ID);
        ValueId intern_null(TypeId type = INVALID_TYPE_ID);
        ValueId intern_aggregate(std::vector<ValueId> elements,
                                 TypeId type = INVALID_TYPE_ID);
        [[nodiscard]] const InternedValue &value(ValueId id) const;

        // ---- dependency graph --------------------------------------------
        void add_dependency(core::FileID from, core::FileID to,
                            DependencyKind kind,
                            StringId label = INVALID_STRING_ID);
        [[nodiscard]] std::vector<DependencyEdge>
        dependencies_of(core::FileID file) const;
        [[nodiscard]] std::vector<DependencyEdge>
        dependents_of(core::FileID file) const;
        [[nodiscard]] std::vector<core::FileID>
        topological_order(const std::vector<core::FileID> &roots = {}) const;
        [[nodiscard]] bool has_cycle(std::vector<core::FileID> *cycle = nullptr) const;

        // ---- diagnostics / housekeeping ----------------------------------
        [[nodiscard]] InternStats stats() const;
        void clear();

    private:
        mutable std::mutex mutex_;

        std::deque<std::string> strings_;
        std::unordered_map<std::string, StringId> string_ids_;

        std::deque<std::string> symbols_;
        std::unordered_map<std::string, SymbolId> symbol_ids_;

        std::deque<InternedType> types_;
        std::unordered_map<TypeKey, TypeId, TypeKeyHash> type_ids_;

        std::deque<InternedValue> values_;
        std::unordered_map<ValueKey, ValueId, ValueKeyHash> value_ids_;

        std::vector<DependencyEdge> edges_;

        std::size_t string_hits_ = 0;
        std::size_t type_hits_ = 0;
        std::size_t value_hits_ = 0;
    };

} // namespace cora::support

#endif // CORA_SUPPORT_INTERNPOOL_H
