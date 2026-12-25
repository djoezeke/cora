/**
 * @file ImportPass.cpp
 * @brief Implements module/import resolution.
 */
#include "ImportPass.h"

namespace cora::sema {

using diag::DiagID;

namespace {

/// @brief Returns the part of `path` after its last `::`.
[[nodiscard]] std::string_view lastComponent(std::string_view path) {
    const std::size_t split = path.rfind("::");
    return split == std::string_view::npos ? path : path.substr(split + 2);
}

/// @brief Splits `text` at commas.
[[nodiscard]] std::vector<std::string> splitList(std::string_view text) {
    std::vector<std::string> parts;
    std::size_t start = 0;
    while (start <= text.size()) {
        std::size_t end = text.find(',', start);
        if (end == std::string_view::npos) {
            end = text.size();
        }
        if (end > start) {
            parts.emplace_back(text.substr(start, end - start));
        }
        start = end + 1;
    }
    return parts;
}

}  // namespace

void ImportResolutionPass::run() {
    m_a.m_imports.assign(m_a.modules.size(), {});
    for (std::uint32_t module = 0; module < m_a.modules.size(); ++module) {
        const std::vector<std::uint32_t>& targets =
            m_a.modules[module].import_targets;
        const bool use_targets = !targets.empty();
        std::size_t import_index = 0;
        for (const cir::Import& import :
             m_a.modules[module].cir->imports) {
            ImportInfo info;
            std::string path = import.name;
            const std::size_t selection = path.find("::{");
            if (selection != std::string::npos) {
                std::string list = path.substr(selection + 3);
                if (!list.empty() && list.back() == '}') {
                    list.pop_back();
                }
                info.symbols = splitList(list);
                path.erase(selection);
            }
            if (path.starts_with("::")) {
                path.erase(0, 2);
            }
            info.name = path;
            if (use_targets) {
                if (import_index < targets.size() &&
                    targets[import_index] < m_a.modules.size()) {
                    info.target = targets[import_index];
                    info.resolved = true;
                }
            } else {
                for (std::uint32_t other = 0;
                     other < m_a.modules.size(); ++other) {
                    if (m_a.modules[other].name == path ||
                        m_a.modules[other].name == lastComponent(path)) {
                        info.target = other;
                        info.resolved = true;
                        break;
                    }
                }
            }
            ++import_index;
            if (!info.resolved) {
                m_a.error(DiagID::err_unresolved_import,
                          Pos{module, cir::NO_DECL}, import.name);
            }
            m_a.m_imports[module].push_back(std::move(info));
        }
    }
}

}  // namespace cora::sema
