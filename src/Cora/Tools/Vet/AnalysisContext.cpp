/**
 * @file AnalysisContext.cpp
 * @brief Implements the read-only compiler facade passed to rules.
 */
#include <Cora/Tools/Vet/AnalysisContext.h>

#include <algorithm>

namespace cora::vet {
namespace {
const ast::AST& emptyAst() {
    static const ast::AST empty;
    return empty;
}
}  // namespace

AnalysisContext::AnalysisContext(AnalysisSession& session,
                                 const SessionFile& file, std::string pass,
                                 NavIndex nav, std::uint32_t function_index)
    : session_(session),
      file_(file),
      pass_(std::move(pass)),
      current_nav_(nav),
      function_index_(function_index) {
    key_.content = file_.content_hash;
    key_.pass = pass_.empty() ? std::string("facts") : pass_;
}

std::string_view AnalysisContext::source() const {
    if (file_.file_id != core::INVALID_FILE_ID) {
        const std::string_view view =
            session_.sourceManager().get_source_view(file_.file_id);
        if (!view.empty()) {
            return view;
        }
    }
    if (file_.ast != nullptr) {
        return file_.ast->source;
    }
    return {};
}

const core::SourceManager& AnalysisContext::sourceManager() const noexcept {
    return session_.sourceManager();
}

const ast::AST& AnalysisContext::ast() const noexcept {
    return file_.ast != nullptr ? *file_.ast : emptyAst();
}

const cora::TokenStream& AnalysisContext::tokens() const noexcept {
    return ast().tokens;
}

const air::Function* AnalysisContext::currentFunction() const noexcept {
    const air::Module* module = session_.air_module();
    if (module == nullptr || function_index_ >= module->functions.size()) {
        return nullptr;
    }
    return &module->functions[function_index_];
}

void AnalysisContext::report(Finding finding) {
    if (finding.file_id == core::INVALID_FILE_ID) {
        finding.file_id = file_.file_id;
    }
    session_.report(std::move(finding));
}

void AnalysisContext::setFact(std::string name, std::string value) {
    session_.database().set_fact(key_, std::move(name), std::move(value));
}

std::optional<std::string> AnalysisContext::getFact(
    std::string_view name) const {
    return session_.database().get_fact(key_, name);
}

core::SourceSpan AnalysisContext::makeSpan(std::uint32_t start,
                                           std::uint32_t end) const noexcept {
    const std::string_view text = source();
    const std::uint32_t limit = static_cast<std::uint32_t>(text.size());
    start = std::min(start, limit);
    end = std::min(end, limit);
    if (end < start) {
        std::swap(start, end);
    }
    return core::SourceSpan{file_.file_id, start, end};
}

core::SourceSpan AnalysisContext::nodeSpan(ast::NodeIndex node) const noexcept {
    const ByteRange range = nodeRange(node);
    return makeSpan(range.start, range.end);
}

ByteRange AnalysisContext::nodeRange(ast::NodeIndex node) const noexcept {
    const ast::AST& tree = ast();
    if (node == ast::Node::Null || node >= tree.nodeCount()) {
        return {};
    }
    const core::SourceSpan span = tree.span(node);
    return ByteRange{span.start_offset, span.end_offset};
}

core::SourceSpan AnalysisContext::tokenSpan(
    ast::TokenIndex token) const noexcept {
    const ByteRange range = tokenRange(token);
    return makeSpan(range.start, range.end);
}

ByteRange AnalysisContext::tokenRange(ast::TokenIndex token) const noexcept {
    const ast::AST& tree = ast();
    if (token == ast::Node::TNull || token >= tree.tokenCount()) {
        return {};
    }
    return ByteRange{tree.tokenStart(token), tree.tokenEnd(token)};
}

std::string_view AnalysisContext::slice(std::uint32_t start,
                                        std::uint32_t end) const noexcept {
    const std::string_view text = source();
    if (start > text.size()) {
        return {};
    }
    end = std::min<std::uint32_t>(end, static_cast<std::uint32_t>(text.size()));
    if (end < start) {
        end = start;
    }
    return text.substr(start, end - start);
}

std::string_view AnalysisContext::tokenText(
    ast::TokenIndex token) const noexcept {
    return ast().tokenText(token);
}

std::uint32_t AnalysisContext::lineOf(std::uint32_t offset) const noexcept {
    if (const core::SourceFile* file =
            session_.sourceManager().get_file(file_.file_id);
        file != nullptr) {
        return file->line_of(offset);
    }
    const std::string_view text = source();
    std::uint32_t line = 1;
    const std::uint32_t limit =
        std::min<std::uint32_t>(offset, static_cast<std::uint32_t>(text.size()));
    for (std::uint32_t i = 0; i < limit; ++i) {
        if (text[i] == '\n') {
            ++line;
        }
    }
    return line;
}

std::uint32_t AnalysisContext::columnOf(std::uint32_t offset) const noexcept {
    if (const core::SourceFile* file =
            session_.sourceManager().get_file(file_.file_id);
        file != nullptr) {
        return file->column_of(offset);
    }
    const std::string_view text = source();
    const std::uint32_t limit =
        std::min<std::uint32_t>(offset, static_cast<std::uint32_t>(text.size()));
    std::uint32_t line_start = 0;
    for (std::uint32_t i = 0; i < limit; ++i) {
        if (text[i] == '\n') {
            line_start = i + 1;
        }
    }
    return offset >= line_start ? offset - line_start + 1 : 1;
}

bool AnalysisContext::nodeInCurrentNav(ast::NodeIndex node) const noexcept {
    if (current_nav_ == INVALID_NAV) {
        return true;
    }
    const NavView* view = nav();
    if (view == nullptr) {
        return false;
    }
    const ByteRange range = nodeRange(node);
    return range.start >= view->range.start && range.start < view->range.end;
}

}  // namespace cora::vet
