/**
 * @file TypePass.cpp
 * @brief Implements declaration, signature, and type resolution.
 */
#include "TypePass.h"
#include "NamePass.h"

#include <algorithm>
#include <cstdint>
#include <string>
#include <utility>

namespace cora::sema {

using diag::DiagID;

TypeId TypeResolutionPass::builtinType(std::string_view name) const {
    // The pool methods intern on first use, so they are not const.
    auto& mutable_pool = const_cast<InternPool&>(m_a.pool);
    if (name == "void") {
        return mutable_pool.void_type();
    }
    if (name == "bool") {
        return mutable_pool.bool_type();
    }
    if (name == "char") {
        return mutable_pool.char_type();
    }
    if (name == "str") {
        return mutable_pool.string_type();
    }
    if (name == "usize") {
        return mutable_pool.size_type(false);
    }
    if (name == "isize") {
        return mutable_pool.size_type(true);
    }
    if (name == "f32") {
        return mutable_pool.float_type(32);
    }
    if (name == "f64") {
        return mutable_pool.float_type(64);
    }
    if (name.size() >= 2 && (name[0] == 'i' || name[0] == 'u')) {
        const std::string_view digits = name.substr(1);
        if (digits == "8" || digits == "16" || digits == "32" ||
            digits == "64") {
            return mutable_pool.int_type(
                static_cast<unsigned>(std::stoul(std::string(digits))),
                name[0] == 'i');
        }
    }
    return 0;
}

std::uint32_t TypeResolutionPass::structDecl(TypeId type) const {
    const auto found = m_a.m_struct_decl.find(type);
    return found == m_a.m_struct_decl.end() ? air::c_no_id : found->second;
}

TypeId TypeResolutionPass::resolveType(const Ctx& ctx, cir::Ref ref,
                                       bool allow_unsized) {
    const TypeId failure = m_a.pool.error_type();
    if (ref == cir::VOID_REF) {
        return m_a.pool.void_type();
    }
    const cir::Chunk& chunk = *ctx.chunk;
    if (!cir::isInstruction(ref) || ref >= chunk.op.size()) {
        return failure;
    }
    const cir::InstData data = chunk.data[ref];
    const Pos here = ctx.at(ref);

    const auto namedType = [&](std::string_view name) -> TypeId {
        if (const TypeId builtin = builtinType(name); builtin != 0) {
            return builtin;
        }
        if (name == "f80" || name == "f128" ||
            (name.size() > 1 && (name[0] == 'i' || name[0] == 'u') &&
             std::ranges::all_of(name.substr(1), [](char ch) {
                 return ch >= '0' && ch <= '9';
             }))) {
            m_a.unsupported(here, "the type '" + std::string(name) +
                                      "' is not supported");
            return failure;
        }
        Entity entity;
        const NameBinding* binding =
            chunk.op[ref] == cir::Op::DeclRef && m_a.names_pass != nullptr
                ? m_a.names_pass->binding(ctx, ref)
                : nullptr;
        if (binding != nullptr && binding->kind == NameBinding::Kind::Error) {
            return failure;
        }
        if (binding != nullptr && binding->kind == NameBinding::Kind::Entity) {
            entity = binding->entity;
        } else {
            entity = m_a.lookup(ctx.module, name);
        }
        if (entity.kind != Entity::Kind::Decl) {
            m_a.error(DiagID::err_undeclared_identifier, here,
                      std::string(name));
            return failure;
        }
        if (entity.is_private) {
            m_a.error(DiagID::err_invalid_operation, here,
                      "'" + std::string(name) + "' is not public");
            return failure;
        }
        const DeclInfo& target = m_a.decls[entity.decl];
        if (m_a.modules[target.module]
                .cir->decls[target.index]
                .kind != cir::DeclKind::Type) {
            m_a.error(DiagID::err_invalid_operation, here,
                      "'" + std::string(name) + "' is not a type");
            return failure;
        }
        return resolve(entity.decl, here) ? m_a.decls[entity.decl].type
                                          : failure;
    };

    switch (chunk.op[ref]) {
        case cir::Op::TypeName:
        case cir::Op::DeclRef:
            return namedType(chunk.strings.at(data.a));
        case cir::Op::PtrType:
        case cir::Op::ConstPtrType:
        case cir::Op::RefType:
        case cir::Op::RefMutType: {
            const TypeId pointee = resolveType(ctx, data.a, true);
            if (pointee == failure) {
                return failure;
            }
            switch (chunk.op[ref]) {
                case cir::Op::PtrType:
                    return m_a.pool.pointer(pointee, true);
                case cir::Op::ConstPtrType:
                    return m_a.pool.pointer(pointee, false);
                case cir::Op::RefType:
                    return m_a.pool.reference(pointee, false);
                default:
                    return m_a.pool.reference(pointee, true);
            }
        }
        case cir::Op::ArrayType: {
            const TypeId element = resolveType(ctx, data.a, false);
            if (element == failure) {
                return failure;
            }
            if (m_a.pool.type(element).key.tag == TypeTag::Void ||
                m_a.pool.type(element).key.tag == TypeTag::Slice) {
                m_a.error(DiagID::err_invalid_operation, here,
                          "an array cannot hold elements of type '" +
                              m_a.name(element) + "'");
                return failure;
            }
            if (data.b == cir::ZERO_REF) {
                if (!allow_unsized) {
                    m_a.error(DiagID::err_invalid_operation, here,
                              "a slice must be behind a reference or pointer");
                    return failure;
                }
                return m_a.pool.slice(element);
            }
            const ConstResult length =
                m_a.evalExpr(ctx, data.b, m_a.pool.size_type(false));
            if (!length.ok) {
                return failure;
            }
            const std::uint64_t count =
                m_a.pool.value(length.value).key.bits;
            if (count > (std::uint64_t{1} << 31U)) {
                m_a.error(DiagID::err_out_of_range, here,
                          std::to_string(count), "array length");
                return failure;
            }
            return m_a.pool.array(element, count);
        }
        case cir::Op::FnType: {
            std::vector<TypeId> params;
            for (const cir::Ref param : cir::viewRefList(chunk, data.b)) {
                const TypeId type = resolveType(ctx, param, false);
                if (type == failure) {
                    return failure;
                }
                params.push_back(type);
            }
            const TypeId result = resolveType(ctx, data.a, false);
            return result == failure
                       ? failure
                       : m_a.pool.function(std::move(params), result);
        }
        case cir::Op::Unsupported:
            m_a.unsupported(here, Analyzer::text(chunk, data.a, data.b));
            return failure;
        default:
            m_a.error(DiagID::err_invalid_operation, here,
                      "expected a type");
            return failure;
    }
}

bool TypeResolutionPass::resolve(std::uint32_t index, const Pos& from) {
    DeclInfo& info = m_a.decls[index];
    if (info.sig == State::Done) {
        return true;
    }
    if (info.sig == State::Failed) {
        return false;
    }
    if (m_a.m_parallel_bodies.load(std::memory_order_acquire)) {
        // Every signature is resolved before the parallel body phase starts;
        // refusing to mutate here keeps the frozen tables read-only.
        return false;
    }
    const cir::Module& source = *m_a.modules[info.module].cir;
    const cir::Decl& decl = source.decls[info.index];
    const cir::Chunk& chunk = source.chunks[decl.chunk_index];
    const bool is_struct =
        !chunk.op.empty() && chunk.op.back() == cir::Op::StructType;
    if (info.sig == State::Resolving) {
        if (is_struct) {
            return true;  // Pointers may name a struct that is being defined.
        }
        m_a.error(DiagID::err_dependency_loop, from, info.key);
        return false;
    }

    info.sig = State::Resolving;
    bool ok = false;
    const cir::Ref last = chunk.op.empty()
                              ? cir::VOID_REF
                              : static_cast<cir::Ref>(chunk.op.size() - 1);
    if (!chunk.op.empty() && chunk.op.back() == cir::Op::Unsupported) {
        m_a.unsupported(
            Pos{info.module, decl.chunk_index, last},
            Analyzer::text(chunk, chunk.data[last].a, chunk.data[last].b));
    } else if (decl.kind == cir::DeclKind::Type) {
        ok = is_struct ? resolveStruct(index) : resolveAlias(index);
    } else if (decl.kind == cir::DeclKind::Function) {
        ok = resolveFunction(index);
    } else if (decl.kind == cir::DeclKind::Global) {
        ok = resolveGlobal(index);
    }
    m_a.decls[index].sig = ok ? State::Done : State::Failed;
    return ok;
}

bool TypeResolutionPass::containsByValue(TypeId type, TypeId target,
                                         int depth) const {
    if (depth > 64) {
        return true;
    }
    const TypeKey& key = m_a.pool.type(type).key;
    if (key.tag == TypeTag::Array) {
        return containsByValue(key.element, target, depth + 1);
    }
    if (key.tag != TypeTag::Struct) {
        return false;
    }
    if (type == target && depth > 0) {
        return true;
    }
    return std::ranges::any_of(
        m_a.pool.fields(type),
        [&](const auto& field) {
            return containsByValue(field.type, target, depth + 1);
        });
}

bool TypeResolutionPass::resolveStruct(std::uint32_t index) {
    DeclInfo& info = m_a.decls[index];
    const Ctx ctx = m_a.contextOf(info);
    const cir::Chunk& chunk = *ctx.chunk;
    const auto inst = static_cast<cir::Ref>(chunk.op.size() - 1);
    const cir::StructTypeView view = cir::viewStructType(chunk, inst);

    const TypeId type = m_a.pool.struct_type(info.qualified);
    info.type = type;
    m_a.m_struct_decl[type] = index;

    std::vector<support::StructField> fields;
    bool ok = true;
    for (std::size_t at = 0; at + 2 < view.fields.size(); at += 3) {
        const std::string_view field_name =
            chunk.strings.at(view.fields[at]);
        const TypeId field_type =
            resolveType(ctx, view.fields[at + 1], false);
        if (field_type == m_a.pool.error_type()) {
            ok = false;
            continue;
        }
        if (m_a.pool.type(field_type).key.tag == TypeTag::Void) {
            m_a.error(DiagID::err_invalid_operation,
                      ctx.at(view.fields[at + 1]),
                      "field '" + std::string(field_name) +
                          "' cannot be void");
            ok = false;
            continue;
        }
        const support::StringId id = m_a.pool.intern_string(field_name);
        if (std::ranges::any_of(
                fields, [&](const support::StructField& other) {
                    return other.name == id;
                })) {
            m_a.error(DiagID::err_redefinition,
                      ctx.at(view.fields[at + 1]),
                      std::string(field_name));
            ok = false;
            continue;
        }
        support::StructField field;
        field.name = id;
        field.type = field_type;
        fields.push_back(field);
    }
    m_a.pool.define_struct(info.qualified, std::move(fields));
    if (ok && containsByValue(type, type, 0)) {
        m_a.error(DiagID::err_invalid_operation, ctx.at(inst),
                  "struct '" + info.key +
                      "' contains itself and has no size");
        ok = false;
    }
    return ok;
}

bool TypeResolutionPass::resolveAlias(std::uint32_t index) {
    DeclInfo& info = m_a.decls[index];
    const Ctx ctx = m_a.contextOf(info);
    const auto inst = static_cast<cir::Ref>(ctx.chunk->op.size() - 1);
    const TypeId type =
        resolveType(ctx, ctx.chunk->data[inst].a, false);
    if (type == m_a.pool.error_type()) {
        return false;
    }
    m_a.decls[index].type = type;
    return true;
}

bool TypeResolutionPass::resolveFunction(std::uint32_t index) {
    DeclInfo& info = m_a.decls[index];
    const Ctx ctx = m_a.contextOf(info);
    const cir::Chunk& chunk = *ctx.chunk;
    const cir::Ref fn = Analyzer::functionInst(chunk);
    if (fn == cir::VOID_REF) {
        return false;
    }
    const cir::FunctionView view = cir::viewFunction(chunk, fn);
    std::vector<TypeId> params;
    std::vector<std::string_view> names;
    bool ok = true;
    for (const cir::Ref param : cir::viewFunctionParams(chunk, fn)) {
        if (!cir::isInstruction(param) || param >= chunk.op.size()) {
            ok = false;
            continue;
        }
        const std::string_view param_name =
            chunk.strings.at(chunk.data[param].a);
        const cir::Ref type_ref = chunk.data[param].b;
        if (type_ref == cir::VOID_REF) {
            m_a.error(DiagID::err_invalid_operation, ctx.at(param),
                      "parameter '" + std::string(param_name) +
                          "' needs a type");
            ok = false;
            continue;
        }
        const TypeId type = resolveType(ctx, type_ref, false);
        if (type == m_a.pool.error_type()) {
            ok = false;
            continue;
        }
        if (m_a.pool.type(type).key.tag == TypeTag::Void) {
            m_a.error(DiagID::err_invalid_operation, ctx.at(param),
                      "parameter '" + std::string(param_name) +
                          "' cannot be void");
            ok = false;
            continue;
        }
        if (!param_name.empty() &&
            std::ranges::find(names, param_name) != names.end()) {
            m_a.error(DiagID::err_redefinition, ctx.at(param),
                      std::string(param_name));
            ok = false;
        }
        names.push_back(param_name);
        params.push_back(type);
    }
    const TypeId result = resolveType(ctx, view.ret_type, false);
    if (result == m_a.pool.error_type()) {
        ok = false;
    }
    if (!ok) {
        return false;
    }
    const TypeId type = m_a.pool.function(std::move(params), result);
    m_a.decls[index].type = type;
    m_a.out.functions[m_a.decls[index].air].type = type;
    return true;
}

bool TypeResolutionPass::resolveGlobal(std::uint32_t index) {
    DeclInfo& info = m_a.decls[index];
    const Ctx ctx = m_a.contextOf(info);
    const cir::Chunk& chunk = *ctx.chunk;

    // The declaration is the last `Alloca`, optionally followed by its
    // initializing `Store`.
    cir::Ref alloca = cir::VOID_REF;
    cir::Ref init = cir::VOID_REF;
    if (!chunk.op.empty() && chunk.op.back() == cir::Op::Store) {
        alloca = chunk.data.back().a;
        init = chunk.data.back().b;
    } else if (!chunk.op.empty() && chunk.op.back() == cir::Op::Alloca) {
        alloca = static_cast<cir::Ref>(chunk.op.size() - 1);
    }
    if (!cir::isInstruction(alloca) || alloca >= chunk.op.size() ||
        chunk.op[alloca] != cir::Op::Alloca) {
        m_a.error(DiagID::err_invalid_operation, ctx.at(alloca),
                  "malformed global declaration");
        return false;
    }
    const cir::AllocaView view = cir::viewAlloca(chunk, alloca);
    const bool is_const = (view.flags & cir::ALLOCA_CONST) != 0;
    const bool is_mutable = (view.flags & cir::ALLOCA_MUTABLE) != 0;

    TypeId declared = 0;
    bool infer_length = false;
    if (view.type != cir::VOID_REF) {
        if (chunk.op[view.type] == cir::Op::ArrayType &&
            chunk.data[view.type].b == cir::ZERO_REF &&
            init != cir::VOID_REF) {
            infer_length = true;
            const TypeId element = resolveType(ctx, chunk.data[view.type].a);
            declared = element == m_a.pool.error_type()
                           ? element
                           : m_a.pool.slice(element);
        } else {
            declared = resolveType(ctx, view.type, false);
        }
        if (declared == m_a.pool.error_type()) {
            return false;
        }
    }

    TypeId type = declared;
    ValueId value = 0;
    if (init != cir::VOID_REF) {
        // An unsized array declaration takes its length from the value.
        ConstResult result = m_a.evalExpr(ctx, init, declared);
        if (!result.ok) {
            return false;
        }
        if (infer_length) {
            const TypeKey& got = m_a.pool.type(result.type).key;
            if (got.tag != TypeTag::Array ||
                got.element != m_a.pool.type(declared).key.element) {
                m_a.error(DiagID::err_type_mismatch, ctx.at(init),
                          m_a.name(declared), m_a.name(result.type));
                return false;
            }
        }
        type = infer_length || declared == 0 ? result.type : declared;
        value = result.value;
        const TypeTag tag = m_a.pool.type(type).key.tag;
        if ((tag == TypeTag::ComptimeInt ||
             tag == TypeTag::ComptimeFloat) &&
            !is_const) {
            // A variable needs a runtime type.
            type = tag == TypeTag::ComptimeInt ? m_a.pool.int_type(32, true)
                                               : m_a.pool.float_type(64);
            const ConstResult fixed = m_a.evalExpr(ctx, init, type);
            if (!fixed.ok) {
                return false;
            }
            value = fixed.value;
        }
    } else if (is_const) {
        m_a.error(DiagID::err_invalid_operation, ctx.at(alloca),
                  "constant '" + info.key + "' needs a value");
        return false;
    } else if (declared == 0) {
        m_a.error(DiagID::err_invalid_operation, ctx.at(alloca),
                  "cannot infer the type of '" + info.key + "'");
        return false;
    } else {
        value = zeroValue(type);
        if (value == 0) {
            m_a.error(DiagID::err_invalid_operation, ctx.at(alloca),
                      "'" + info.key + "' of type '" + m_a.name(type) +
                          "' needs an initial value");
            return false;
        }
    }

    const TypeTag tag = m_a.pool.type(type).key.tag;
    if (tag == TypeTag::Void || tag == TypeTag::Null) {
        m_a.error(DiagID::err_invalid_operation, ctx.at(alloca),
                  "'" + info.key + "' cannot have type '" +
                      m_a.name(type) + "'");
        return false;
    }
    m_a.decls[index].type = type;
    m_a.decls[index].value = value;
    m_a.decls[index].is_mutable = !is_const && is_mutable;
    air::Global& global = m_a.out.globals[m_a.decls[index].air];
    global.type = type;
    global.init = value;
    global.is_mutable = m_a.decls[index].is_mutable;
    return true;
}

ValueId TypeResolutionPass::zeroValue(TypeId type) {
    const TypeKey& key = m_a.pool.type(type).key;
    switch (key.tag) {
        case TypeTag::Int:
            return m_a.pool.intern_int(0, type);
        case TypeTag::UInt:
            return m_a.pool.intern_uint(0, type);
        case TypeTag::Float:
            return m_a.pool.intern_float(0.0, type);
        case TypeTag::Bool:
            return m_a.pool.intern_bool(false);
        case TypeTag::Char:
            return m_a.pool.intern_char(0, type);
        case TypeTag::String:
            return m_a.pool.intern_string_value("", type);
        case TypeTag::Pointer:
            return m_a.pool.intern_null(type);
        case TypeTag::Array: {
            if (key.length > (std::uint64_t{1} << 20U)) {
                return 0;
            }
            const ValueId element = zeroValue(key.element);
            if (element == 0 && key.length != 0) {
                return 0;
            }
            return m_a.pool.intern_aggregate(
                std::vector<ValueId>(
                    static_cast<std::size_t>(key.length), element),
                type);
        }
        case TypeTag::Struct: {
            const auto* defaults = structDefaults(type, Pos{});
            if (defaults == nullptr) {
                return 0;
            }
            std::vector<ValueId> elements;
            const auto& fields = m_a.pool.fields(type);
            for (std::size_t index = 0; index < fields.size(); ++index) {
                const ValueId value = (*defaults)[index] != 0
                                          ? (*defaults)[index]
                                          : zeroValue(fields[index].type);
                if (value == 0) {
                    return 0;
                }
                elements.push_back(value);
            }
            return m_a.pool.intern_aggregate(std::move(elements), type);
        }
        default:
            return 0;
    }
}

const std::vector<ValueId>* TypeResolutionPass::structDefaults(
    TypeId type, const Pos& from) {
    const std::uint32_t index = structDecl(type);
    if (index == air::c_no_id) {
        return nullptr;
    }
    DeclInfo& info = m_a.decls[index];
    if (info.defaults == State::Done) {
        return &info.field_defaults;
    }
    if (info.defaults == State::Failed) {
        return nullptr;
    }
    if (m_a.m_parallel_bodies.load(std::memory_order_acquire)) {
        // `resolveDeclarations` freezes every struct's defaults serially, so
        // this should only be reachable through an unresolved/failed struct.
        return nullptr;
    }
    if (info.defaults == State::Resolving) {
        m_a.error(DiagID::err_dependency_loop, from,
                  "default values of " + info.key);
        return nullptr;
    }
    if (info.sig == State::Failed) {
        return nullptr;
    }
    info.defaults = State::Resolving;
    const Ctx ctx = m_a.contextOf(info);
    const auto inst = static_cast<cir::Ref>(ctx.chunk->op.size() - 1);
    const cir::StructTypeView view = cir::viewStructType(*ctx.chunk, inst);
    const auto& fields = m_a.pool.fields(type);
    std::vector<ValueId> values(fields.size(), 0);
    bool ok = true;
    for (std::size_t field = 0, at = 0;
         field < fields.size() && at + 2 < view.fields.size();
         ++field, at += 3) {
        const cir::Ref value_ref = view.fields[at + 2];
        if (value_ref == cir::VOID_REF) {
            continue;
        }
        const ConstResult result =
            m_a.evalExpr(ctx, value_ref, fields[field].type);
        if (result.ok) {
            values[field] = result.value;
        } else {
            ok = false;
        }
    }
    m_a.decls[index].field_defaults = std::move(values);
    m_a.decls[index].defaults = ok ? State::Done : State::Failed;
    return ok ? &m_a.decls[index].field_defaults : nullptr;
}

void TypeResolutionPass::resolveDeclarations() {
    for (std::uint32_t index = 0; index < m_a.decls.size(); ++index) {
        if (m_a.decls[index].ignored) {
            continue;
        }
        const cir::Module& source =
            *m_a.modules[m_a.decls[index].module].cir;
        const cir::Decl& decl =
            source.decls[m_a.decls[index].index];
        const cir::Chunk& chunk = source.chunks[decl.chunk_index];
        const Pos where{
            m_a.decls[index].module, decl.chunk_index,
            chunk.op.empty()
                ? cir::VOID_REF
                : static_cast<cir::Ref>(chunk.op.size() - 1)};
        switch (decl.kind) {
            case cir::DeclKind::Type:
                if (resolve(index, where) &&
                    m_a.decls[index].type != 0 &&
                    m_a.pool.type(m_a.decls[index].type).key.tag ==
                        TypeTag::Struct) {
                    (void)structDefaults(m_a.decls[index].type, where);
                }
                break;
            case cir::DeclKind::Global:
                (void)resolve(index, where);
                break;
            case cir::DeclKind::Function: {
                if (!resolve(index, where)) {
                    break;
                }
                const cir::Ref fn = Analyzer::functionInst(chunk);
                if (cir::viewFunction(chunk, fn).body == cir::VOID_REF &&
                    !decl.is_extern) {
                    m_a.error(DiagID::err_invalid_operation, where,
                              "function '" + m_a.decls[index].key +
                                  "' is declared but never defined");
                }
                break;
            }
            case cir::DeclKind::Comptime: {
                if (chunk.op.empty()) {
                    break;
                }
                if (chunk.op.back() == cir::Op::Unsupported) {
                    m_a.unsupported(
                        where, Analyzer::text(chunk, chunk.data.back().a,
                                              chunk.data.back().b));
                } else if (chunk.op.back() == cir::Op::Comptime) {
                    Ctx ctx;
                    ctx.module = m_a.decls[index].module;
                    ctx.chunk_index = decl.chunk_index;
                    ctx.chunk = &chunk;
                    (void)m_a.evalComptime(ctx, where.ref, nullptr);
                }
                break;
            }
            case cir::DeclKind::Test:
                break;
        }
    }
    // Freeze every reachable struct's field defaults before the parallel body
    // phase. A forward or aliased path must not leave a lazily-computed
    // default to mutate `DeclInfo` concurrently with body analysis.
    for (std::uint32_t index = 0; index < m_a.decls.size(); ++index) {
        if (m_a.decls[index].ignored) {
            continue;
        }
        const TypeId type = m_a.decls[index].type;
        if (type == 0 ||
            m_a.pool.type(type).key.tag != TypeTag::Struct) {
            continue;
        }
        const std::uint32_t owner = structDecl(type);
        if (owner == air::c_no_id || m_a.decls[owner].ignored ||
            m_a.decls[owner].sig != State::Done ||
            m_a.decls[owner].defaults != State::Unresolved) {
            continue;
        }
        const cir::Module& source =
            *m_a.modules[m_a.decls[owner].module].cir;
        const cir::Decl& decl = source.decls[m_a.decls[owner].index];
        const cir::Chunk& chunk = source.chunks[decl.chunk_index];
        const Pos where{m_a.decls[owner].module, decl.chunk_index,
                        chunk.op.empty()
                            ? cir::VOID_REF
                            : static_cast<cir::Ref>(
                                  chunk.op.size() - 1)};
        (void)structDefaults(type, where);
    }
}

void TypeResolutionPass::run() { resolveDeclarations(); }

}  // namespace cora::sema
