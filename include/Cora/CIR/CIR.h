/**
 * @file CIR.h
 *
 * Cora Intermediate Representation.
 */
#ifndef CORA_CIR_CIR_H
#define CORA_CIR_CIR_H

#include <cstdint>
#include <iosfwd>
#include <string>
#include <vector>

namespace cora::cir
{

        // Header metadata for serialization / caching
struct Header {
    uint32_t magic;
    uint32_t version;
    uint32_t tags_len;
    uint32_t data_len;
    uint32_t string_len;
    uint32_t extra_len;
};

#pragma pack(push, 1)

            struct Inst
        {

            using Data = std::uint64_t;

/**
 * @brief A 32-bit reference: sentinel or instruction index.
 * Values:
 *           0     = none
 *          1..15  = static sentinels (zero, one, unreachable, void, …)
 *          >=16   = from_index(idx) → points at instruction idx
 */
    enum class Ref : std::uint32_t{
        none = 0,
        zero = 1,
        one  = 2,
        unreachable_value = 3,
        void_value = 4,
        static_len = 16,
        index_base = static_len,
    };

    enum class Tag : std::uint16_t
    {
    invalid = 0,

    // Declarations
    declaration,
    param,
    struct_decl,
    enum_decl,
    func_decl,

    // Blocks / control flow
    block,
    loop,
    br,
    condbr,
    ret,

    // Memory
    alloc,
    load,
    store,

    // Literals
    int_literal,
    float_literal,
    string_literal,
    bool_literal,

    // Arithmetic
    add, sub, mul, div_, mod, neg,

    // Comparison
    eq, neq, lt, lte, gt, gte,

    // Logical
    logical_and, logical_or, logical_not,

    // Types
    typeof_, elem_type, optional_type, ptr_type,

    // Calls / builtins
    call,
    compile_error,
    import,

    COUNT,
    };

    enum class Ref : std::uint8_t {
        // Special sentinels occupy the low range
    none = 0,
    zero = 1,
    one  = 2,
    unreachable_value = 3,
    };

            
            Tag tag; // 1 byte
            Data data; // // 8 bytes (payload)
        };
    #pragma pack(pop)



    class CIR
    {
        using EIndex = std::uint32_t;
    using Byte = std::uint8_t;
    
    public:

            uint32_t inst_count() const { return (uint32_t)tags.size(); }

    Inst get(uint32_t idx) const {
        assert(idx < insts.size());
        return insts[idx];
    }

    InstRef push(Inst inst) {
        uint32_t idx = (uint32_t)insts.size();
        insts.push_back(inst);
        return Ref::from_index(idx);
    }

    std::string_view str_at(uint32_t start, uint32_t len) const {
        return std::string_view(bytes.data() + start, len);
    }

    public:

    std::vector<Inst>  insts;
    std::vector<Byte>   bytes;
    std::vector<EIndex> extra;

    };

} // namespace cora::cir

#endif // CORA_CIR_CIR_H
