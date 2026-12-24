/**
 * @file AnalysisSession.cpp
 * @brief Implements source binding, navigation construction, and per-thread
 *        scratch/finding state.
 */
#include <Cora/Tools/Vet/AnalysisSession.h>

#include <algorithm>
#include <string_view>

namespace cora::vet {
namespace {

[[nodiscard]] bool produces_cir_decl(ast::Node::Tag tag) noexcept {
    using Tag = ast::Node::Tag;
    switch (tag) {
        case Tag::FnDecl:
        case Tag::LetDecl:
        case Tag::ConstDecl:
        case Tag::StructDecl:
        case Tag::TypeDecl:
            return true;
        default:
            return false;
    }
}

[[nodiscard]] std::string navName(const ast::AST& ast,
                                  ast::NodeIndex node) {
    if (node == ast::Node::Null || node >= ast.nodeCount()) {
        return {};
    }
    const ast::TokenIndex token = ast.mainToken(node);
    if (token != ast::Node::TNull) {
        const std::string_view text = ast.tokenText(token);
        if (!text.empty()) {
            return std::string(text);
        }
    }
    return {};
}

}  // namespace

AnalysisSession::AnalysisSession(const AnalysisConfig& config,
                                 AnalysisDatabase& database)
    : config_(config), database_(database) {}

AnalysisSession::~AnalysisSession() = default;

core::FileID AnalysisSession::register_source(std::string path,
                                              std::string source) {
    return sources_.add_virtual_file(path, std::move(source));
}

core::FileID AnalysisSession::add_unit(std::string path, std::string source,
                                       const ast::AST* ast,
                                       const cir::Module* cir,
                                       std::uint32_t module_index,
                                       std::string module_name) {
    const ContentHash hash = hash_bytes(source);
    const core::FileID id =
        sources_.add_virtual_file(path, std::move(source), false);
    SessionFile* existing = nullptr;
    for (SessionFile& candidate : files_) {
        if (candidate.path == sources_.normalize_path(path)) {
            existing = &candidate;
            break;
        }
    }
    if (existing != nullptr) {
        if (id != core::INVALID_FILE_ID) {
            existing->file_id = id;
        }
        existing->path = sources_.get_file(id) != nullptr
                             ? sources_.get_file(id)->path()
                             : std::move(path);
        existing->module_index = module_index;
        existing->module_name = std::move(module_name);
        existing->content_hash = hash;
        existing->ast = ast;
        existing->cir = cir;
        rebuild_navigation();
        return existing->file_id;
    }
    SessionFile file;
    file.file_id = id;
    file.path = sources_.get_file(id) != nullptr
                    ? sources_.get_file(id)->path()
                    : std::move(path);
    file.module_index = module_index;
    file.module_name = std::move(module_name);
    file.content_hash = hash;
    file.ast = ast;
    file.cir = cir;
    files_.push_back(std::move(file));
    rebuild_navigation();
    return id;
}

core::FileID AnalysisSession::add_unit(std::string path, const ast::AST& ast,
                                       const cir::Module* cir,
                                       std::uint32_t module_index) {
    return add_unit(std::move(path), ast.source, &ast, cir, module_index);
}

void AnalysisSession::rebuild_navigation() {
    navs_.clear();
    for (std::size_t file_index = 0; file_index < files_.size(); ++file_index) {
        SessionFile& file = files_[file_index];
        file.navs.clear();
        file.cir_decl_navs.clear();
        if (file.cir != nullptr) {
            file.cir_decl_navs.assign(file.cir->decls.size(), INVALID_NAV);
        }
        if (file.ast == nullptr) {
            continue;
        }
        const ast::AST& ast = *file.ast;
        std::size_t cir_index = 0;
        for (std::size_t decl_index = 0; decl_index < ast.decls.size();
             ++decl_index) {
            const ast::DeclInfo& decl = ast.decls[decl_index];
            if (decl.node == ast::Node::Null || decl.node >= ast.nodeCount()) {
                continue;
            }
            NavView nav;
            nav.index = static_cast<NavIndex>(navs_.size());
            nav.unit_index = static_cast<std::uint32_t>(file_index);
            nav.decl_index = static_cast<std::uint32_t>(decl_index);
            nav.node = decl.node;
            nav.node_begin = decl.node_begin;
            nav.node_end = decl.node_end;
            nav.file_id = file.file_id;
            nav.name = navName(ast, decl.node);
            nav.range.start = decl.start_offset;
            nav.range.end = decl.end_offset;
            if (nav.range.end <= nav.range.start) {
                const core::SourceSpan span = ast.span(decl.node);
                nav.range.start = span.start_offset;
                nav.range.end = span.end_offset;
            }
            const NavIndex nav_index = nav.index;
            navs_.push_back(std::move(nav));
            file.navs.push_back(nav_index);
            if (produces_cir_decl(ast.tag(decl.node)) && file.cir != nullptr) {
                if (cir_index < file.cir->decls.size()) {
                    file.cir_decl_navs[cir_index] = nav_index;
                }
                ++cir_index;
            }
        }
    }
}

SessionFile* AnalysisSession::file(core::FileID id) {
    for (SessionFile& candidate : files_) {
        if (candidate.file_id == id) {
            return &candidate;
        }
    }
    return nullptr;
}

const SessionFile* AnalysisSession::file(core::FileID id) const {
    for (const SessionFile& candidate : files_) {
        if (candidate.file_id == id) {
            return &candidate;
        }
    }
    return nullptr;
}

const NavView* AnalysisSession::nav(NavIndex index) const noexcept {
    if (index == INVALID_NAV || index >= navs_.size()) {
        return nullptr;
    }
    return &navs_[index];
}

const NavView* AnalysisSession::nav_for_cir_decl(
    std::uint32_t unit_index, std::uint32_t cir_decl) const {
    const SessionFile* found = nullptr;
    if (unit_index < files_.size() &&
        files_[unit_index].module_index == unit_index) {
        found = &files_[unit_index];
    }
    if (found == nullptr) {
        for (const SessionFile& candidate : files_) {
            if (candidate.module_index == unit_index) {
                found = &candidate;
                break;
            }
        }
    }
    if (found == nullptr || cir_decl >= found->cir_decl_navs.size()) {
        return nullptr;
    }
    const NavIndex index = found->cir_decl_navs[cir_decl];
    if (index == INVALID_NAV) {
        return nullptr;
    }
    return nav(index);
}

std::size_t AnalysisSession::current_thread_slot() {
    const std::thread::id id = std::this_thread::get_id();
    std::lock_guard<std::mutex> lock(thread_mutex_);
    const auto found = thread_slots_.find(id);
    if (found != thread_slots_.end()) {
        return found->second;
    }
    const std::size_t slot = threads_.size();
    threads_.push_back(std::make_unique<PerThread>());
    thread_slots_.emplace(id, slot);
    return slot;
}

PerThread& AnalysisSession::per_thread() {
    const std::size_t slot = current_thread_slot();
    std::lock_guard<std::mutex> lock(thread_mutex_);
    return *threads_[slot];
}

void AnalysisSession::report(Finding finding) {
    per_thread().findings.push_back(std::move(finding));
}

void AnalysisSession::report_all(const std::vector<Finding>& findings) {
    PerThread& scratch = per_thread();
    scratch.findings.insert(scratch.findings.end(), findings.begin(),
                            findings.end());
}

std::vector<Finding> AnalysisSession::collect_findings() const {
    std::lock_guard<std::mutex> lock(thread_mutex_);
    std::vector<Finding> result;
    std::size_t total = 0;
    for (const auto& thread : threads_) {
        total += thread->findings.size();
    }
    result.reserve(total);
    for (const auto& thread : threads_) {
        result.insert(result.end(), thread->findings.begin(),
                      thread->findings.end());
    }
    return result;
}

void AnalysisSession::clear_findings() {
    std::lock_guard<std::mutex> lock(thread_mutex_);
    for (const auto& thread : threads_) {
        thread->clear_findings();
        thread->reset_arena();
    }
}

}  // namespace cora::vet
