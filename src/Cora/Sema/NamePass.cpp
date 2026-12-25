/**
 * @file NamePass.cpp
 * @brief Implements name lookup, body binding resolution, and local
 *        redefinition checks.
 */
#include "NamePass.h"

#include <algorithm>
#include <string>
#include <unordered_map>

namespace cora::sema {

using diag::DiagID;

namespace {

/// @brief Returns the part of `path` after its last `::`.
[[nodiscard]] std::string_view lastComponent(std::string_view path) {
    const std::size_t split = path.rfind("::");
    return split == std::string_view::npos ? path : path.substr(split + 2);
}

}  // namespace

std::uint32_t NameResolutionPass::findKey(std::uint32_t module,
                                          std::string_view key) const {
    if (module >= m_a.m_by_key.size()) {
        return air::c_no_id;
    }
    const auto found = m_a.m_by_key[module].find(std::string(key));
    return found == m_a.m_by_key[module].end() ? air::c_no_id : found->second;
}

Entity NameResolutionPass::lookupIn(std::uint32_t from, std::uint32_t module,
                                    std::string_view name) const {
    Entity entity;
    const std::uint32_t found = findKey(module, name);
    if (found == air::c_no_id) {
        return entity;
    }
    entity.kind = Entity::Kind::Decl;
    entity.decl = found;
    entity.module = module;
    const cir::Decl& decl =
        m_a.modules[m_a.decls[found].module]
            .cir->decls[m_a.decls[found].index];
    entity.is_private = module != from && !decl.is_export;
    return entity;
}

Entity NameResolutionPass::lookup(std::uint32_t module,
                                  std::string_view path) const {
    if (const Entity local = lookupIn(module, module, path);
        local.kind != Entity::Kind::None) {
        return local;
    }
    if (path.find("::") == std::string_view::npos) {
        for (const ImportInfo& import : m_a.m_imports[module]) {
            if (import.resolved &&
                std::ranges::find(import.symbols, std::string(path)) !=
                    import.symbols.end()) {
                if (const Entity found =
                        lookupIn(module, import.target, path);
                    found.kind != Entity::Kind::None) {
                    return found;
                }
            }
        }
    }
    const std::size_t split = path.find("::");
    const std::string_view head =
        split == std::string_view::npos ? path : path.substr(0, split);
    const std::string_view rest = split == std::string_view::npos
                                      ? std::string_view{}
                                      : path.substr(split + 2);
    for (const ImportInfo& import : m_a.m_imports[module]) {
        if (!import.resolved ||
            (import.name != head && lastComponent(import.name) != head)) {
            continue;
        }
        Entity found;
        if (rest.empty()) {
            found.kind = Entity::Kind::Module;
            found.module = import.target;
            return found;
        }
        found = lookupIn(module, import.target, rest);
        if (found.kind != Entity::Kind::None) {
            return found;
        }
    }
    if (path == "assert") {
        Entity builtin;
        builtin.kind = Entity::Kind::Builtin;
        return builtin;
    }
    return {};
}

Entity NameResolutionPass::lookupMember(TypeId type,
                                        std::string_view name) const {
    const std::uint32_t owner = m_a.structDecl(type);
    if (owner == air::c_no_id) {
        return {};
    }
    const std::string key = m_a.decls[owner].key + "::" + std::string(name);
    return lookupIn(m_a.decls[owner].module, m_a.decls[owner].module, key);
}

std::unordered_map<cir::Ref, NameBinding>& NameResolutionPass::mapFor(
    const Ctx& ctx) {
    return m_bindings[ctx.module][ctx.chunk_index];
}

const NameBinding* NameResolutionPass::binding(const Ctx& ctx,
                                               cir::Ref ref) const {
    if (ctx.module >= m_bindings.size() ||
        ctx.chunk_index >= m_bindings[ctx.module].size()) {
        return nullptr;
    }
    const auto& map = m_bindings[ctx.module][ctx.chunk_index];
    const auto found = map.find(ref);
    return found == map.end() ? nullptr : &found->second;
}

void NameResolutionPass::resolveDeclRefs(const Ctx& ctx) {
    const cir::Chunk& chunk = *ctx.chunk;
    auto& bindings = mapFor(ctx);
    for (cir::Ref ref = 0; ref < chunk.op.size(); ++ref) {
        if (chunk.op[ref] != cir::Op::DeclRef) {
            continue;
        }
        const std::string_view name =
            chunk.strings.at(chunk.data[ref].a);
        NameBinding binding;
        Entity entity = lookup(ctx.module, name);
        if (entity.kind == Entity::Kind::None) {
            m_a.error(DiagID::err_undeclared_identifier, ctx.at(ref),
                      std::string(name));
            binding.kind = NameBinding::Kind::Error;
        } else if (entity.is_private) {
            m_a.error(DiagID::err_invalid_operation, ctx.at(ref),
                      "'" + std::string(name) + "' is not public");
            binding.kind = NameBinding::Kind::Error;
        } else {
            binding.kind = NameBinding::Kind::Entity;
            binding.entity = entity;
        }
        bindings[ref] = binding;
    }
}

void NameResolutionPass::checkLocalRedefinitions(const Ctx& ctx) {
    const cir::Chunk& chunk = *ctx.chunk;
    const auto membersOf = [&](cir::Ref ref) -> std::span<const cir::Ref> {
        if (!cir::isInstruction(ref) || ref >= chunk.op.size()) {
            return {};
        }
        if (chunk.op[ref] == cir::Op::Block) {
            return cir::viewBlock(chunk, ref);
        }
        if (chunk.op[ref] == cir::Op::Loop) {
            return cir::viewLoop(chunk, ref);
        }
        return {};
    };

    for (cir::Ref scope = 0; scope < chunk.op.size(); ++scope) {
        if (chunk.op[scope] != cir::Op::Block &&
            chunk.op[scope] != cir::Op::Loop) {
            continue;
        }
        std::unordered_map<std::string_view, cir::Ref> names;
        for (const cir::Ref member : membersOf(scope)) {
            if (!cir::isInstruction(member) || member >= chunk.op.size()) {
                continue;
            }
            if (chunk.op[member] == cir::Op::Alloca) {
                const cir::AllocaView view =
                    cir::viewAlloca(chunk, member);
                const std::string_view name =
                    chunk.strings.at(view.name);
                if (name.empty() || name.front() == '$') {
                    continue;
                }
                const auto inserted = names.emplace(name, member);
                if (!inserted.second) {
                    m_a.error(DiagID::err_redefinition, ctx.at(member),
                              std::string(name));
                }
            } else if (chunk.op[member] == cir::Op::ForIn) {
                const cir::ForInView view = cir::viewForIn(chunk, member);
                const cir::Ref binding_ref = view.binding;
                if (!cir::isInstruction(binding_ref) ||
                    binding_ref >= chunk.op.size() ||
                    chunk.op[binding_ref] != cir::Op::Alloca) {
                    continue;
                }
                const cir::AllocaView binding =
                    cir::viewAlloca(chunk, binding_ref);
                const std::string_view name =
                    chunk.strings.at(binding.name);
                if (name.empty() || name.front() == '$') {
                    continue;
                }
                const auto inserted = names.emplace(name, binding_ref);
                if (!inserted.second) {
                    m_a.error(DiagID::err_redefinition,
                              ctx.at(binding_ref), std::string(name));
                }
            }
        }
    }
}

NameBinding NameResolutionPass::resolveStatic(const Ctx& ctx,
                                              cir::Ref ref) {
    const cir::Chunk& chunk = *ctx.chunk;
    if (!cir::isInstruction(ref) || ref >= chunk.op.size()) {
        return {};
    }
    auto& bindings = mapFor(ctx);
    if (const auto found = bindings.find(ref); found != bindings.end()) {
        return found->second;
    }
    const cir::InstData data = chunk.data[ref];
    NameBinding result;
    if (chunk.op[ref] == cir::Op::DeclRef) {
        // Every `DeclRef` is resolved eagerly by `run`; a missing entry means
        // this chunk was not part of the analyzed module set.
        return result;
    }
    if (chunk.op[ref] != cir::Op::FieldAccess ||
        !cir::isInstruction(data.a) || data.a >= chunk.op.size() ||
        (chunk.op[data.a] != cir::Op::DeclRef &&
         chunk.op[data.a] != cir::Op::FieldAccess)) {
        return result;
    }
    const NameBinding base = resolveStatic(ctx, data.a);
    if (base.kind == NameBinding::Kind::Unresolved) {
        return result;
    }
    if (base.kind == NameBinding::Kind::Error) {
        result.kind = NameBinding::Kind::Error;
        bindings[ref] = result;
        return result;
    }
    const std::string_view member = chunk.strings.at(data.b);
    const Entity entity = base.entity;
    if (entity.kind == Entity::Kind::Module) {
        const Entity found =
            lookupIn(ctx.module, entity.module, member);
        if (found.kind == Entity::Kind::None) {
            m_a.error(DiagID::err_undeclared_identifier, ctx.at(ref),
                      std::string(member));
            result.kind = NameBinding::Kind::Error;
        } else if (found.is_private) {
            m_a.error(DiagID::err_invalid_operation, ctx.at(ref),
                      "'" + std::string(member) + "' is not public");
            result.kind = NameBinding::Kind::Error;
        } else {
            result.kind = NameBinding::Kind::Entity;
            result.entity = found;
        }
        bindings[ref] = result;
        return result;
    }
    if (entity.kind == Entity::Kind::Decl) {
        const cir::Decl& decl =
            m_a.modules[m_a.decls[entity.decl].module]
                .cir->decls[m_a.decls[entity.decl].index];
        if (decl.kind != cir::DeclKind::Type) {
            return result;
        }
        if (!m_a.resolve(entity.decl, ctx.at(ref)) ||
            m_a.decls[entity.decl].type == 0) {
            result.kind = NameBinding::Kind::Error;
            bindings[ref] = result;
            return result;
        }
        const Entity found =
            lookupMember(m_a.decls[entity.decl].type, member);
        if (found.kind == Entity::Kind::None) {
            m_a.error(DiagID::err_no_such_member, ctx.at(ref),
                      std::string(member));
            result.kind = NameBinding::Kind::Error;
        } else {
            result.kind = NameBinding::Kind::Entity;
            result.entity = found;
        }
        bindings[ref] = result;
        return result;
    }
    return result;
}

void NameResolutionPass::resolveStaticMembers(const Ctx& ctx) {
    const cir::Chunk& chunk = *ctx.chunk;
    for (cir::Ref ref = 0; ref < chunk.op.size(); ++ref) {
        if (chunk.op[ref] == cir::Op::FieldAccess) {
            (void)resolveStatic(ctx, ref);
        }
    }
}

void NameResolutionPass::resolveStaticMembers() {
    for (std::uint32_t module = 0; module < m_a.modules.size(); ++module) {
        const cir::Module& source = *m_a.modules[module].cir;
        for (std::uint32_t chunk_index = 0;
             chunk_index < source.chunks.size(); ++chunk_index) {
            Ctx ctx;
            ctx.module = module;
            ctx.chunk_index = chunk_index;
            ctx.chunk = &source.chunks[chunk_index];
            resolveStaticMembers(ctx);
        }
    }
}

void NameResolutionPass::run() {
    m_bindings.assign(m_a.modules.size(), {});
    for (std::uint32_t module = 0; module < m_a.modules.size(); ++module) {
        const cir::Module& source = *m_a.modules[module].cir;
        m_bindings[module].resize(source.chunks.size());
        for (std::uint32_t chunk_index = 0;
             chunk_index < source.chunks.size(); ++chunk_index) {
            Ctx ctx;
            ctx.module = module;
            ctx.chunk_index = chunk_index;
            ctx.chunk = &source.chunks[chunk_index];
            resolveDeclRefs(ctx);
            checkLocalRedefinitions(ctx);
        }
    }
}

}  // namespace cora::sema
