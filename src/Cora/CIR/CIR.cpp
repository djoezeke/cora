#include <Cora/CIR/CIR.h>
#include <Cora/CIR/Inst.h>
#include <Cora/CIR/Reader.h>
#include <Cora/CIR/Writer.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <ostream>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace cora::cir
{
    namespace
    {
        constexpr std::array<std::uint8_t, 8> cir_magic{
            'C', 'O', 'R', 'A', 'C', 'I', 'R', '1'};

        class binary_writer
        {
        public:
            explicit binary_writer(std::vector<std::uint8_t> &bytes)
                : m_bytes(bytes)
            {
            }

            void u8(std::uint8_t value) { m_bytes.push_back(value); }
            void u32(std::uint32_t value)
            {
                for (unsigned shift = 0; shift < 32; shift += 8)
                    u8(static_cast<std::uint8_t>(value >> shift));
            }
            void u64(std::uint64_t value)
            {
                for (unsigned shift = 0; shift < 64; shift += 8)
                    u8(static_cast<std::uint8_t>(value >> shift));
            }
            void string(std::string_view value)
            {
                u64(static_cast<std::uint64_t>(value.size()));
                m_bytes.insert(m_bytes.end(), value.begin(), value.end());
            }
            void digest(const core::Digest &value)
            {
                m_bytes.insert(m_bytes.end(), value.bytes.begin(),
                               value.bytes.end());
            }
            void span(const core::SourceSpan &value)
            {
                u32(value.file_id);
                u32(value.start_offset);
                u32(value.end_offset);
            }
            void real(double value)
            {
                std::uint64_t bits = 0;
                static_assert(sizeof(bits) == sizeof(value),
                              "unexpected double representation");
                std::memcpy(&bits, &value, sizeof(bits));
                u64(bits);
            }

        private:
            std::vector<std::uint8_t> &m_bytes;
        };

        class binary_reader
        {
        public:
            explicit binary_reader(const std::vector<std::uint8_t> &bytes,
                                   std::size_t offset = 0)
                : m_bytes(bytes), m_offset(offset)
            {
            }

            bool u8(std::uint8_t &value)
            {
                if (m_offset >= m_bytes.size())
                    return false;
                value = m_bytes[m_offset++];
                return true;
            }
            bool u32(std::uint32_t &value)
            {
                value = 0;
                for (unsigned shift = 0; shift < 32; shift += 8)
                {
                    std::uint8_t part = 0;
                    if (!u8(part))
                        return false;
                    value |= static_cast<std::uint32_t>(part) << shift;
                }
                return true;
            }
            bool u64(std::uint64_t &value)
            {
                value = 0;
                for (unsigned shift = 0; shift < 64; shift += 8)
                {
                    std::uint8_t part = 0;
                    if (!u8(part))
                        return false;
                    value |= static_cast<std::uint64_t>(part) << shift;
                }
                return true;
            }
            bool count(std::size_t &value)
            {
                std::uint64_t wide = 0;
                if (!u64(wide) ||
                    wide > static_cast<std::uint64_t>(
                               std::numeric_limits<std::size_t>::max()) ||
                    wide > remaining())
                    return false;
                value = static_cast<std::size_t>(wide);
                return true;
            }
            bool string(std::string &value)
            {
                std::size_t length = 0;
                if (!count(length) || length > remaining())
                    return false;
                value.assign(reinterpret_cast<const char *>(m_bytes.data() +
                                                            m_offset),
                             length);
                m_offset += length;
                return true;
            }
            bool digest(core::Digest &value)
            {
                if (remaining() < value.bytes.size())
                    return false;
                std::copy_n(m_bytes.begin() +
                                static_cast<std::ptrdiff_t>(m_offset),
                            value.bytes.size(), value.bytes.begin());
                m_offset += value.bytes.size();
                return true;
            }
            bool span(core::SourceSpan &value)
            {
                return u32(value.file_id) && u32(value.start_offset) &&
                       u32(value.end_offset);
            }
            bool real(double &value)
            {
                std::uint64_t bits = 0;
                if (!u64(bits))
                    return false;
                std::memcpy(&value, &bits, sizeof(value));
                return true;
            }
            [[nodiscard]] std::size_t remaining() const noexcept
            {
                return m_bytes.size() - m_offset;
            }
            [[nodiscard]] bool finished() const noexcept
            {
                return m_offset == m_bytes.size();
            }

        private:
            const std::vector<std::uint8_t> &m_bytes;
            std::size_t m_offset = 0;
        };

        void write_inst(binary_writer &out, const Inst &value)
        {
            out.u8(static_cast<std::uint8_t>(value.tag));
            out.u32(value.a);
            out.u32(value.b);
            out.u32(value.c);
            out.u32(value.d);
            out.u32(static_cast<std::uint32_t>(value.op));
            out.u64(static_cast<std::uint64_t>(value.int_value));
            out.real(value.float_value);
            out.u8(value.bool_value ? 1 : 0);
            out.u32(value.name);
            out.u32(value.type_ref);
            out.u32(value.extra);
            out.u32(value.extra_count);
            out.u32(value.flags);
            out.span(value.span);
        }

        bool read_inst(binary_reader &in, Inst &value)
        {
            std::uint8_t tag = 0;
            std::uint32_t op = 0;
            std::uint64_t integer = 0;
            std::uint8_t boolean = 0;
            if (!in.u8(tag) || !in.u32(value.a) || !in.u32(value.b) ||
                !in.u32(value.c) || !in.u32(value.d) || !in.u32(op) ||
                !in.u64(integer) || !in.real(value.float_value) ||
                !in.u8(boolean) || !in.u32(value.name) ||
                !in.u32(value.type_ref) || !in.u32(value.extra) ||
                !in.u32(value.extra_count) || !in.u32(value.flags) ||
                !in.span(value.span) || boolean > 1)
                return false;
            value.tag = static_cast<Tag>(tag);
            value.op = static_cast<Token::Tag>(op);
            value.int_value = static_cast<std::int64_t>(integer);
            value.bool_value = boolean != 0;
            return true;
        }

        void write_cir(binary_writer &out, const CIR &value)
        {
            out.u64(value.bodies.size());
            for (const Body &body : value.bodies)
            {
                out.string(body.name);
                out.u64(body.insts.size());
                for (std::size_t index = 0; index < body.insts.size(); ++index)
                    write_inst(out, body.insts[index]);
                out.u64(body.extra.size());
                for (const std::uint32_t extra : body.extra)
                    out.u32(extra);
                out.u64(body.params.size());
                for (const Param &param : body.params)
                {
                    out.u32(param.name);
                    out.u32(param.type_ref);
                    out.span(param.span);
                }
                out.u64(body.fields.size());
                for (const Field &field : body.fields)
                {
                    out.u32(field.name);
                    out.u32(field.type_ref);
                    out.span(field.span);
                }
                out.u32(body.return_type);
                out.u32(body.alias_type);
                out.u64(body.roots.size());
                for (const IIndex root : body.roots)
                    out.u32(root);
                out.u32(body.index);
                out.u8(body.is_function ? 1 : 0);
                out.u8(body.is_type_alias ? 1 : 0);
                out.u8(body.is_extern ? 1 : 0);
            }

            out.u64(value.imports.size());
            for (const CIR::Import &import : value.imports)
            {
                out.string(import.module);
                out.u64(import.symbols.size());
                for (const std::string &symbol : import.symbols)
                    out.string(symbol);
            }
            out.u64(value.strings.size());
            for (const std::string &string : value.strings)
                out.string(string);
            out.u64(value.types.size());
            for (const TypeRefInfo &type : value.types)
            {
                out.u8(static_cast<std::uint8_t>(type.kind));
                out.u32(type.name);
                out.u32(type.element);
                out.u64(type.length);
                out.u64(type.params.size());
                for (const TIndex param : type.params)
                    out.u32(param);
                out.u32(type.result);
                out.span(type.span);
            }
            out.u64(value.errors.size());
            for (const std::string &error : value.errors)
                out.string(error);
            out.u64(value.declaration_keys.size());
            for (const core::Digest &key : value.declaration_keys)
                out.digest(key);
            out.digest(value.source_digest);
            out.u64(value.revision);
            out.u64(value.token_count);
            out.u64(value.line_count);
        }

        bool read_cir(binary_reader &in, CIR &value)
        {
            const auto read_count = [&in](std::size_t &count)
            { return in.count(count); };
            const auto read_u64_size = [&in](std::size_t &count)
            {
                std::uint64_t wide = 0;
                if (!in.u64(wide) ||
                    wide > static_cast<std::uint64_t>(
                               std::numeric_limits<std::size_t>::max()))
                    return false;
                count = static_cast<std::size_t>(wide);
                return true;
            };
            std::size_t body_count = 0;
            if (!read_count(body_count))
                return false;
            value.bodies.reserve(body_count);
            for (std::size_t body_index = 0; body_index < body_count;
                 ++body_index)
            {
                Body body;
                std::size_t item_count = 0;
                if (!in.string(body.name) || !read_count(item_count))
                    return false;
                body.insts.clear();
                body.insts.reserve(item_count);
                for (std::size_t index = 0; index < item_count; ++index)
                {
                    Inst instruction;
                    if (!read_inst(in, instruction))
                        return false;
                    body.insts.push_back(instruction);
                }
                if (!read_count(item_count))
                    return false;
                body.extra.clear();
                body.extra.reserve(item_count);
                for (std::size_t index = 0; index < item_count; ++index)
                {
                    std::uint32_t extra = 0;
                    if (!in.u32(extra))
                        return false;
                    body.extra.push_back(extra);
                }
                if (!read_count(item_count))
                    return false;
                body.params.reserve(item_count);
                for (std::size_t index = 0; index < item_count; ++index)
                {
                    Param param;
                    if (!in.u32(param.name) || !in.u32(param.type_ref) ||
                        !in.span(param.span))
                        return false;
                    body.params.push_back(param);
                }
                if (!read_count(item_count))
                    return false;
                body.fields.reserve(item_count);
                for (std::size_t index = 0; index < item_count; ++index)
                {
                    Field field;
                    if (!in.u32(field.name) || !in.u32(field.type_ref) ||
                        !in.span(field.span))
                        return false;
                    body.fields.push_back(field);
                }
                if (!in.u32(body.return_type) || !in.u32(body.alias_type) ||
                    !read_count(item_count))
                    return false;
                body.roots.reserve(item_count);
                for (std::size_t index = 0; index < item_count; ++index)
                {
                    IIndex root = INull;
                    if (!in.u32(root))
                        return false;
                    body.roots.push_back(root);
                }
                std::uint8_t is_function = 0;
                std::uint8_t is_type_alias = 0;
                std::uint8_t is_extern = 0;
                if (!in.u32(body.index) || !in.u8(is_function) ||
                    !in.u8(is_type_alias) || !in.u8(is_extern) ||
                    is_function > 1 || is_type_alias > 1 || is_extern > 1)
                    return false;
                body.is_function = is_function != 0;
                body.is_type_alias = is_type_alias != 0;
                body.is_extern = is_extern != 0;
                value.bodies.push_back(std::move(body));
            }

            std::size_t item_count = 0;
            if (!read_count(item_count))
                return false;
            value.imports.reserve(item_count);
            for (std::size_t index = 0; index < item_count; ++index)
            {
                CIR::Import import;
                std::size_t symbol_count = 0;
                if (!in.string(import.module) || !read_count(symbol_count))
                    return false;
                import.symbols.reserve(symbol_count);
                for (std::size_t symbol_index = 0; symbol_index < symbol_count;
                     ++symbol_index)
                {
                    std::string symbol;
                    if (!in.string(symbol))
                        return false;
                    import.symbols.push_back(std::move(symbol));
                }
                value.imports.push_back(std::move(import));
            }
            if (!read_count(item_count))
                return false;
            value.strings.reserve(item_count);
            for (std::size_t index = 0; index < item_count; ++index)
            {
                std::string string;
                if (!in.string(string) ||
                    value.internString(string) != index)
                    return false;
            }
            if (!read_count(item_count))
                return false;
            value.types.reserve(item_count);
            for (std::size_t index = 0; index < item_count; ++index)
            {
                TypeRefInfo type;
                std::uint8_t kind = 0;
                std::size_t param_count = 0;
                if (!in.u8(kind) || !in.u32(type.name) ||
                    !in.u32(type.element) || !in.u64(type.length) ||
                    !read_count(param_count))
                    return false;
                type.kind = static_cast<TypeRefKind>(kind);
                type.params.reserve(param_count);
                for (std::size_t param_index = 0; param_index < param_count;
                     ++param_index)
                {
                    TIndex param = TNull;
                    if (!in.u32(param))
                        return false;
                    type.params.push_back(param);
                }
                if (!in.u32(type.result) || !in.span(type.span))
                    return false;
                value.types.push_back(std::move(type));
            }
            if (!read_count(item_count))
                return false;
            value.errors.reserve(item_count);
            for (std::size_t index = 0; index < item_count; ++index)
            {
                std::string error;
                if (!in.string(error))
                    return false;
                value.errors.push_back(std::move(error));
            }
            if (!read_count(item_count))
                return false;
            value.declaration_keys.resize(item_count);
            for (core::Digest &key : value.declaration_keys)
            {
                if (!in.digest(key))
                    return false;
            }
            if (!in.digest(value.source_digest) ||
                !read_u64_size(value.revision) ||
                !read_u64_size(value.token_count) ||
                !read_u64_size(value.line_count))
                return false;
            return true;
        }

    } // namespace

    const char *tagName(Tag tag) noexcept
    {
        switch (tag)
        {
        case Tag::Invalid:
            return "Invalid";
        case Tag::StructDecl:
            return "StructDecl";
        case Tag::FnDecl:
            return "FnDecl";
        case Tag::LetDecl:
            return "LetDecl";
        case Tag::TypeAlias:
            return "TypeAlias";
        case Tag::Import:
            return "Import";
        case Tag::Block:
            return "Block";
        case Tag::ExprStmt:
            return "ExprStmt";
        case Tag::If:
            return "If";
        case Tag::While:
            return "While";
        case Tag::ForC:
            return "ForC";
        case Tag::ForRange:
            return "ForRange";
        case Tag::Return:
            return "Return";
        case Tag::Break:
            return "Break";
        case Tag::Continue:
            return "Continue";
        case Tag::Defer:
            return "Defer";
        case Tag::Identifier:
            return "Identifier";
        case Tag::IntLit:
            return "IntLit";
        case Tag::FloatLit:
            return "FloatLit";
        case Tag::StringLit:
            return "StringLit";
        case Tag::CharLit:
            return "CharLit";
        case Tag::BoolLit:
            return "BoolLit";
        case Tag::NullLit:
            return "NullLit";
        case Tag::Unary:
            return "Unary";
        case Tag::Binary:
            return "Binary";
        case Tag::Assign:
            return "Assign";
        case Tag::Call:
            return "Call";
        case Tag::FieldAccess:
            return "FieldAccess";
        case Tag::Index:
            return "Index";
        case Tag::ArrayInit:
            return "ArrayInit";
        case Tag::StructInit:
            return "StructInit";
        case Tag::Paren:
            return "Paren";
        case Tag::Malformed:
            return "Malformed";
        }
        return "?";
    }

    void CIR::dump(std::ostream &out) const
    {
        out << "CIR bodies=" << bodies.size() << " strings=" << strings.size()
            << " types=" << types.size() << " errors=" << errors.size() << '\n';

        for (const Import &import : imports)
        {
            out << "import " << import.module;
            if (!import.symbols.empty())
            {
                out << "::{";
                for (std::size_t index = 0; index < import.symbols.size(); ++index)
                {
                    if (index != 0)
                        out << ", ";
                    out << import.symbols[index];
                }
                out << '}';
            }
            out << '\n';
        }

        for (std::size_t body_index = 0; body_index < bodies.size(); ++body_index)
        {
            const Body &body = bodies[body_index];
            out << "body[" << body_index << "] " << body.name;
            if (body.is_extern)
                out << " extern";
            out << " params=" << body.params.size() << '\n';

            for (std::size_t index = 1; index < body.insts.size(); ++index)
            {
                const Inst &instruction = body.insts[index];
                out << "  [" << index << "] " << tagName(instruction.tag);

                if (instruction.name != TNull)
                    out << " name=" << string(instruction.name);
                if (instruction.op != Token::Tag::T_EOF)
                    out << " op=" << static_cast<int>(instruction.op);
                if (instruction.tag == Tag::IntLit ||
                    instruction.tag == Tag::CharLit ||
                    instruction.tag == Tag::BoolLit)
                    out << " value=" << instruction.int_value;
                if (instruction.tag == Tag::BoolLit)
                    out << " bool=" << (instruction.bool_value ? "true" : "false");
                if (instruction.tag == Tag::FloatLit)
                    out << " value=" << instruction.float_value;
                if (instruction.tag == Tag::StringLit)
                    out << " text=\"" << string(instruction.name) << '"';
                if (instruction.type_ref != TNull)
                    out << " type=" << instruction.type_ref;
                if (instruction.a != INull)
                    out << " a=" << instruction.a;
                if (instruction.b != INull)
                    out << " b=" << instruction.b;
                if (instruction.c != INull)
                    out << " c=" << instruction.c;
                if (instruction.d != INull)
                    out << " d=" << instruction.d;
                if (instruction.extra != ENull)
                    out << " extra=" << instruction.extra
                        << '+' << instruction.extra_count;
                out << '\n';
            }
        }

        for (const std::string &error : errors)
            out << "error: " << error << '\n';
    }

    std::vector<std::uint8_t> Writer::write(const CIR &cir,
                                            const core::Digest &cache_key)
    {
        std::vector<std::uint8_t> bytes;
        bytes.reserve(128);
        bytes.insert(bytes.end(), cir_magic.begin(), cir_magic.end());
        binary_writer out(bytes);
        out.u32(1);
        out.digest(cache_key);
        write_cir(out, cir);
        return bytes;
    }

    std::optional<CIR> Reader::read(
        const std::vector<std::uint8_t> &bytes,
        const core::Digest &expected_cache_key, std::string *error)
    {
        const auto fail = [error](const char *message) -> std::optional<CIR>
        {
            if (error != nullptr)
                *error = message;
            return std::nullopt;
        };
        if (bytes.size() < cir_magic.size() ||
            !std::equal(cir_magic.begin(), cir_magic.end(),
                        bytes.begin()))
            return fail("invalid CIR artifact magic or version");

        binary_reader in(bytes, cir_magic.size());
        CIR result;
        std::uint32_t version = 0;
        core::Digest cache_key;
        if (!in.u32(version) || version != 1 || !in.digest(cache_key) ||
            cache_key != expected_cache_key || !read_cir(in, result) ||
            !in.finished())
            return fail("invalid CIR cache artifact");
        return result;
    }

} // namespace cora::cir
