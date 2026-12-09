#ifndef CORA_AIR_AIR_H
#define CORA_AIR_AIR_H

#include <Cora/AIR/Inst.h>

#include <cassert>
#include <cstdint>
#include <memory>
#include <optional>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace cora::air
{
    // ===========================================================================
    // Type representation — minimal, AIR-internal.
    // Full type interning lives in Cora/Type/; AIR keeps a compact handle.
    // ===========================================================================
    enum class TypeKind : uint8_t
    {
        Void,
        Bool,
        Int,
        Float,
        Ptr,
        Ref,
        Aggregate,
        Function,
        Unknown,
    };

    struct Type
    {
        TypeKind kind = TypeKind::Unknown;
        uint8_t bit_width = 0;  // for Int/Float
        uint8_t mutability = 0; // for Ref (0 = shared, 1 = unique)
        uint32_t payload = 0;   // aggregate/function index
    };
    using TypeId = uint32_t;

    class TypeInterner
    {
    public:
        TypeId intern(Type t)
        {
            for (uint32_t i = 0; i < types_.size(); ++i)
            {
                if (same(types_[i], t))
                    return i;
            }
            types_.push_back(t);
            return static_cast<uint32_t>(types_.size() - 1);
        }
        const Type &at(TypeId id) const { return types_.at(id); }
        uint32_t size() const noexcept { return static_cast<uint32_t>(types_.size()); }
        void clear() noexcept { types_.clear(); }
        const std::vector<Type> &all() const noexcept { return types_; }
        std::vector<Type> &all_mut() noexcept { return types_; }

    private:
        static bool same(const Type &a, const Type &b) noexcept
        {
            return a.kind == b.kind && a.bit_width == b.bit_width &&
                   a.mutability == b.mutability && a.payload == b.payload;
        }
        std::vector<Type> types_;
    };

    // ===========================================================================
    // InstRef — stable handle into the SoA arrays
    // ===========================================================================
    struct InstRef
    {
        uint32_t index = UINT32_MAX;
        bool valid() const noexcept { return index != UINT32_MAX; }
        static InstRef make(uint32_t i) noexcept { return InstRef{i}; }
    };

    // ===========================================================================
    // Basic blocks
    // ===========================================================================
    enum class TerminatorKind : uint8_t
    {
        Goto,
        Branch,
        Switch,
        Return,
        Unreachable,
    };

    struct Block
    {
        uint32_t first_inst = 0;
        uint32_t inst_count = 0;
        TerminatorKind term = TerminatorKind::Unreachable;
        uint32_t term_extra = 0;
    };

    // ===========================================================================
    // Air — the representation
    // ===========================================================================
    class Air
    {
    public:
        // SoA instruction storage
        std::vector<Inst::Tag> tags;
        std::vector<Inst::Data> data;

        // Shared variable-length payload pool (u32 array)
        std::vector<uint32_t> extra;

        // Basic blocks
        std::vector<Block> blocks;

        // Type interner
        TypeInterner types;

        // Interned string pool (for string_literal). Index 0 is sentinel.
        std::vector<uint8_t> string_bytes;
        std::unordered_map<std::string_view, uint32_t> string_table;

        // Liveness companion — optional, populated after codegen analysis.
        // Stored indirectly so Air remains copyable and AIR.h does not need
        // the complete Liveness definition.
        std::shared_ptr<class Liveness> liveness;

        // ---- construction ----------------------------------------------------
        Air();
        Air(const Air &) = default;
        Air &operator=(const Air &) = default;
        Air(Air &&) noexcept = default;
        Air &operator=(Air &&) noexcept = default;

        // ---- instruction emission -------------------------------------------
        InstRef push(Inst::Tag tag, Inst::Data d);
        size_t size() const noexcept { return tags.size(); }
        bool empty() const noexcept { return tags.empty(); }

        Inst::Tag tag_of(InstRef ref) const;
        Inst::Data data_of(InstRef ref) const;
        bool valid_ref(InstRef ref) const noexcept;

        // ---- extra pool ------------------------------------------------------
        uint32_t extra_append(uint32_t v);
        uint32_t extra_append(const uint32_t *v, size_t n);
        uint32_t extra_at(uint32_t idx) const;
        uint32_t extra_size() const noexcept { return static_cast<uint32_t>(extra.size()); }

        // ---- blocks ----------------------------------------------------------
        uint32_t begin_block();
        void end_block(uint32_t block_id, TerminatorKind term,
                       std::initializer_list<uint32_t> term_payload);

        // ---- strings ---------------------------------------------------------
        uint32_t intern_string(std::string_view s);
        std::string_view null_terminated_string(uint32_t start) const;

        // ---- invariants ------------------------------------------------------
        bool invariants_hold() const noexcept;

        // ---- reset -----------------------------------------------------------
        void clear() noexcept;
    };

} // namespace cora::air

#endif // CORA_AIR_AIR_H
