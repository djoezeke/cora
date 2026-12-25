/**
 * @file CollectPass.cpp
 * @brief Implements declaration collection and top-level name merging.
 */
#include "CollectPass.h"

namespace cora::sema {

using diag::DiagID;

std::string DeclarationCollectionPass::receiverOwner(
    const cir::Chunk& chunk) const {
    const cir::Ref fn = Analyzer::functionInst(chunk);
    if (fn == cir::VOID_REF) {
        return {};
    }
    const auto params = cir::viewFunctionParams(chunk, fn);
    if (params.empty() || !cir::isInstruction(params[0]) ||
        params[0] >= chunk.op.size()) {
        return {};
    }
    cir::Ref type = chunk.data[params[0]].b;
    for (int depth = 0;
         depth < 8 && cir::isInstruction(type) && type < chunk.op.size();
         ++depth) {
        switch (chunk.op[type]) {
            case cir::Op::PtrType:
            case cir::Op::ConstPtrType:
            case cir::Op::RefType:
            case cir::Op::RefMutType:
                type = chunk.data[type].a;
                break;
            case cir::Op::TypeName:
                return std::string(chunk.strings.at(chunk.data[type].a));
            default:
                return {};
        }
    }
    return {};
}

void DeclarationCollectionPass::registerDecls(std::uint32_t module) {
    const cir::Module& source = *m_a.modules[module].cir;
    const bool multi = m_a.modules.size() > 1;
    for (std::uint32_t index = 0; index < source.decls.size(); ++index) {
        const cir::Decl& decl = source.decls[index];
        DeclInfo info;
        info.module = module;
        info.index = index;
        if (decl.chunk_index >= source.chunks.size()) {
            info.sig = State::Failed;
            info.ignored = true;
            m_a.decls.push_back(std::move(info));
            continue;
        }
        std::string owner = decl.owner;
        if (owner.empty() && decl.has_receiver &&
            decl.kind == cir::DeclKind::Function) {
            owner = receiverOwner(source.chunks[decl.chunk_index]);
        }
        info.key = owner.empty() ? decl.name : owner + "::" + decl.name;
        info.qualified =
            multi ? m_a.modules[module].name + "::" + info.key : info.key;
        m_a.decls.push_back(std::move(info));
    }
}

void DeclarationCollectionPass::run() {
    m_a.m_by_key.assign(m_a.modules.size(), {});
    std::vector<std::uint32_t> first_decl(m_a.modules.size() + 1, 0);
    for (std::uint32_t module = 0; module < m_a.modules.size(); ++module) {
        first_decl[module] = static_cast<std::uint32_t>(m_a.decls.size());
        registerDecls(module);
    }
    first_decl[m_a.modules.size()] =
        static_cast<std::uint32_t>(m_a.decls.size());

    const auto is_forward = [this](const DeclInfo& info) {
        const cir::Module& source = *m_a.modules[info.module].cir;
        const cir::Decl& decl = source.decls[info.index];
        if (decl.kind != cir::DeclKind::Function || decl.is_extern) {
            return false;
        }
        const cir::Chunk& chunk = source.chunks[decl.chunk_index];
        const cir::Ref fn = Analyzer::functionInst(chunk);
        return fn != cir::VOID_REF &&
               cir::viewFunction(chunk, fn).body == cir::VOID_REF;
    };

    // Names, forward declarations, and duplicates.
    for (std::uint32_t index = 0; index < m_a.decls.size(); ++index) {
        DeclInfo& info = m_a.decls[index];
        if (info.ignored) {
            continue;
        }
        const cir::Decl& decl =
            m_a.modules[info.module].cir->decls[info.index];
        if (decl.kind == cir::DeclKind::Comptime ||
            decl.kind == cir::DeclKind::Test || info.key.empty()) {
            continue;
        }
        auto& names = m_a.m_by_key[info.module];
        const auto found = names.find(info.key);
        if (found == names.end()) {
            names.emplace(info.key, index);
            continue;
        }
        DeclInfo& previous = m_a.decls[found->second];
        const bool previous_forward = is_forward(previous);
        const bool current_forward = is_forward(info);
        const Pos where{
            info.module, decl.chunk_index,
            static_cast<cir::Ref>(
                m_a.modules[info.module]
                    .cir->chunks[decl.chunk_index]
                    .op.size() -
                1)};
        if (current_forward) {
            info.ignored = true;
        } else if (previous_forward) {
            previous.ignored = true;
            found->second = index;
        } else {
            m_a.error(DiagID::err_redefinition, where, info.key);
            info.sig = State::Failed;
            info.ignored = true;
        }
    }

    // AIR entities. Their indices stay fixed from here on.
    for (std::uint32_t index = 0; index < m_a.decls.size(); ++index) {
        DeclInfo& info = m_a.decls[index];
        if (info.ignored) {
            continue;
        }
        const cir::Decl& decl =
            m_a.modules[info.module].cir->decls[info.index];
        if (decl.kind == cir::DeclKind::Function) {
            air::Function function;
            function.name = info.qualified;
            function.is_extern = decl.is_extern;
            function.is_export = decl.is_export;
            function.module = info.module;
            function.decl = info.index;
            info.air = static_cast<std::uint32_t>(m_a.out.functions.size());
            m_a.function_decl.push_back(index);
            m_a.out.functions.push_back(std::move(function));
        } else if (decl.kind == cir::DeclKind::Global) {
            air::Global global;
            global.name = info.qualified;
            global.is_export = decl.is_export;
            global.module = info.module;
            global.decl = info.index;
            info.air = static_cast<std::uint32_t>(m_a.out.globals.size());
            m_a.out.globals.push_back(std::move(global));
        }
    }
}

}  // namespace cora::sema
