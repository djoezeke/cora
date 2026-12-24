/**
 * @file AnalysisContext.h
 * @brief Read-only compiler facade and finding/fact sink passed to rules.
 */
#ifndef CORA_TOOLS_VET_ANALYSIS_CONTEXT_H
#define CORA_TOOLS_VET_ANALYSIS_CONTEXT_H

#include <Cora/Tools/Vet/AnalysisRule.h>
#include <Cora/Tools/Vet/AnalysisSession.h>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace cora::vet {

/// @brief Read-only compiler data facade exposed during rule execution.
class AnalysisContext {
   public:
    AnalysisContext(AnalysisSession& session, const SessionFile& file,
                    std::string pass = {},
                    NavIndex nav = INVALID_NAV,
                    std::uint32_t function_index = UINT32_MAX);

    // ---- current task ----------------------------------------------------
    [[nodiscard]] core::FileID fileId() const noexcept { return file_.file_id; }
    [[nodiscard]] std::string_view filePath() const noexcept { return file_.path; }
    [[nodiscard]] std::string_view source() const;
    [[nodiscard]] const core::SourceManager& sourceManager() const noexcept;
    [[nodiscard]] const ast::AST& ast() const noexcept;
    [[nodiscard]] const cora::TokenStream& tokens() const noexcept;
    [[nodiscard]] const cir::Module* cir() const noexcept { return file_.cir; }
    [[nodiscard]] const air::Module* air() const noexcept {
        return session_.air_module();
    }
    [[nodiscard]] const air::Module* airModule() const noexcept {
        return session_.air_module();
    }
    [[nodiscard]] const support::InternPool* pool() const noexcept {
        return session_.intern_pool();
    }
    [[nodiscard]] const support::InternPool* internPool() const noexcept {
        return pool();
    }
    [[nodiscard]] const std::vector<sema::Diagnostic>* semaDiagnostics()
        const noexcept {
        return session_.sema_diagnostics();
    }

    // ---- navigation / AIR -------------------------------------------------
    [[nodiscard]] NavIndex currentNav() const noexcept { return current_nav_; }
    [[nodiscard]] const NavView* nav() const noexcept {
        return session_.nav(current_nav_);
    }
    [[nodiscard]] const NavView* nav(NavIndex index) const noexcept {
        return session_.nav(index);
    }
    [[nodiscard]] const std::vector<NavView>& navs() const noexcept {
        return session_.navs();
    }
    [[nodiscard]] std::uint32_t currentFunctionIndex() const noexcept {
        return function_index_;
    }
    [[nodiscard]] const air::Function* currentFunction() const noexcept;

    // ---- services ---------------------------------------------------------
    [[nodiscard]] AnalysisSession& session() noexcept { return session_; }
    [[nodiscard]] const AnalysisSession& session() const noexcept {
        return session_;
    }
    /// @brief Returns the current session file descriptor, or null.
    [[nodiscard]] const SessionFile& sessionFile() const noexcept {
        return file_;
    }
    /// @brief Returns the cache key for the current task.
    [[nodiscard]] const AnalysisKey& cacheKey() const noexcept { return key_; }
    [[nodiscard]] const AnalysisConfig& config() const noexcept {
        return session_.config();
    }
    [[nodiscard]] AnalysisDatabase& database() noexcept {
        return session_.database();
    }
    [[nodiscard]] PerThread& scratch() { return session_.per_thread(); }

    /// @brief Reports a finding. The current file id is filled when missing.
    void report(Finding finding);

    /// @brief Stores a fact in the content-addressed database under this task.
    void setFact(std::string name, std::string value);
    /// @brief Reads a fact associated with this file/task.
    [[nodiscard]] std::optional<std::string> getFact(
        std::string_view name) const;

    // ---- source helpers ---------------------------------------------------
    [[nodiscard]] core::SourceSpan makeSpan(std::uint32_t start,
                                            std::uint32_t end) const noexcept;
    [[nodiscard]] core::SourceSpan nodeSpan(ast::NodeIndex node) const noexcept;
    [[nodiscard]] core::SourceSpan tokenSpan(ast::TokenIndex token) const noexcept;
    [[nodiscard]] std::string_view slice(std::uint32_t start,
                                         std::uint32_t end) const noexcept;
    [[nodiscard]] std::string_view tokenText(ast::TokenIndex token) const noexcept;
    [[nodiscard]] std::uint32_t lineOf(std::uint32_t offset) const noexcept;
    [[nodiscard]] std::uint32_t columnOf(std::uint32_t offset) const noexcept;
    [[nodiscard]] ByteRange nodeRange(ast::NodeIndex node) const noexcept;
    [[nodiscard]] ByteRange tokenRange(ast::TokenIndex token) const noexcept;

    // ---- navigation helpers ----------------------------------------------
    /// @brief Returns true when `node` lies inside the current nav range.
    [[nodiscard]] bool nodeInCurrentNav(ast::NodeIndex node) const noexcept;

   private:
    AnalysisSession& session_;
    const SessionFile& file_;
    std::string pass_;
    NavIndex current_nav_ = INVALID_NAV;
    std::uint32_t function_index_ = UINT32_MAX;
    AnalysisKey key_{};
};

}  // namespace cora::vet

#endif  // CORA_TOOLS_VET_ANALYSIS_CONTEXT_H
