/**
 * @file CIR.h
 *
 * Cora Intermediate Representation.
 */
#ifndef CORA_CIR_CIR_H
#define CORA_CIR_CIR_H

#include <Cora/CIR/Inst.h>
#include <Cora/Support/Digest.h>

#include <cstddef>
#include <cstdint>
#include <iosfwd>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace cora::cir
{

    /// The complete CIR for one translation unit.
    struct CIR
    {
        using IIndex = cir::IIndex;
        using EIndex = cir::EIndex;
        using BIndex = cir::BIndex;
        using TIndex = cir::TIndex;

        std::vector<Body> bodies;
        struct Import
        {
            std::string module;
            std::vector<std::string> symbols;
        };
        std::vector<Import> imports;
        std::vector<std::string> strings;
        std::vector<TypeRefInfo> types;
        std::vector<std::string> errors;
        /// Stable fingerprints make unchanged top-level bodies reusable.
        std::vector<core::Digest> declaration_keys;
        core::Digest source_digest{};
        std::uint64_t revision = 0;

        std::size_t token_count = 0;
        std::size_t line_count = 0;

        [[nodiscard]] std::uint32_t internString(std::string_view text)
        {
            const auto existing = string_indices.find(std::string(text));
            if (existing != string_indices.end())
                return existing->second;
            strings.emplace_back(text);
            const auto index = static_cast<std::uint32_t>(strings.size() - 1);
            string_indices.emplace(strings.back(), index);
            return index;
        }

        [[nodiscard]] std::string_view string(std::uint32_t index) const noexcept
        {
            return index < strings.size() ? std::string_view(strings[index])
                                          : std::string_view{};
        }

        [[nodiscard]] TIndex addType(TypeRefInfo type)
        {
            const TIndex at = static_cast<TIndex>(types.size());
            types.push_back(std::move(type));
            return at;
        }

        [[nodiscard]] BIndex addBody(std::string name)
        {
            const BIndex at = static_cast<BIndex>(bodies.size());
            bodies.push_back(Body{});
            Body &body = bodies.back();
            body.name = std::move(name);
            body.index = at;
            return at;
        }

        [[nodiscard]] ListView extraList(const Body &body, EIndex at,
                                         std::uint32_t count) const noexcept
        {
            if (at == ENull || count == 0 || at >= body.extra.size())
                return {};
            const std::size_t available = body.extra.size() - at;
            const std::size_t actual =
                count < available ? static_cast<std::size_t>(count) : available;
            return ListView{body.extra.data() + at, actual};
        }

        [[nodiscard]] ListView extraList(const Body &body, const Inst &inst) const noexcept
        {
            return extraList(body, inst.extra, inst.extra_count);
        }

        [[nodiscard]] Inst inst(const Body &body, IIndex index) const noexcept
        {
            static const Inst empty{};
            return index < body.insts.size() ? body.insts[index] : empty;
        }

        void dump(std::ostream &out) const;

        void clear()
        {
            bodies.clear();
            imports.clear();
            strings.clear();
            string_indices.clear();
            types.clear();
            errors.clear();
            declaration_keys.clear();
            source_digest = {};
            revision = 0;
            token_count = 0;
            line_count = 0;
        }

    private:
        std::unordered_map<std::string, std::uint32_t> string_indices;
    };

    struct CIRIncrementalResult
    {
        CIR cir;
        std::size_t reused_declarations = 0;
        std::size_t rebuilt_declarations = 0;
        bool reused_all = false;
    };

} // namespace cora::cir

#endif // CORA_CIR_CIR_H
